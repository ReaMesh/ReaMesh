//! Windows side of nearby sessions (see nearby.rs), on the WinRT Bluetooth
//! APIs. It mirrors src/ble.m: a host publishes one GATT service with one
//! readable characteristic answered from the current payload and advertises
//! only the service UUID; a scanner watches for that UUID, connects, reads the
//! characteristic and hands the text to `on_found`.
//!
//! Every WinRT object lives on one worker thread, fed by a channel; the Tauri
//! commands only post to it and read atomics, so nothing blocks the main
//! thread. Reads run on short-lived threads of their own (at most
//! `MAX_CONNECTING`), each operation bounded by the read's deadline.

use std::collections::{HashMap, HashSet};
use std::sync::atomic::{AtomicBool, AtomicI32, Ordering};
use std::sync::mpsc::{channel, sync_channel, Sender};
use std::sync::{Arc, Mutex, OnceLock};
use std::time::{Duration, Instant};

use windows::core::{RuntimeType, GUID};
use windows::Devices::Bluetooth::Advertisement::{
    BluetoothLEAdvertisementReceivedEventArgs, BluetoothLEAdvertisementWatcher,
    BluetoothLEAdvertisementWatcherStatus, BluetoothLEScanningMode,
};
use windows::Devices::Bluetooth::GenericAttributeProfile::{
    GattCharacteristicProperties, GattCommunicationStatus, GattDeviceService,
    GattLocalCharacteristic, GattLocalCharacteristicParameters, GattProtectionLevel,
    GattProtocolError, GattReadRequest, GattReadRequestedEventArgs, GattServiceProvider,
    GattServiceProviderAdvertisementStatus, GattServiceProviderAdvertisementStatusChangedEventArgs,
    GattServiceProviderAdvertisingParameters, GattSession,
    GattSessionStatus, GattSessionStatusChangedEventArgs,
};
use windows::Devices::Bluetooth::{
    BluetoothAdapter, BluetoothAddressType, BluetoothCacheMode, BluetoothError, BluetoothLEDevice,
};
use windows::Devices::Radios::{Radio, RadioAccessStatus, RadioState};
use windows::Foundation::TypedEventHandler;
use windows::Storage::Streams::{DataReader, DataWriter};
use windows_future::IAsyncOperation;

const SERVICE: GUID = GUID::from_u128(0xFC403C43_CEB1_43BD_9890_FD4198392FDD);
const PAYLOAD: GUID = GUID::from_u128(0x176F36B1_74E7_4B2F_A3C4_24620E09B8CD);
const MAX_PAYLOAD: usize = 512;
// The same host is read again at most this often (its ports change when it
// re-hosts), and a read that hangs is given up after CONNECT_TIMEOUT.
const REREAD_INTERVAL: Duration = Duration::from_secs(20);
const CONNECT_TIMEOUT: Duration = Duration::from_secs(8);
// Advertisements are readable by anyone nearby: bound the work one can cause.
const MAX_CONNECTING: usize = 3;
const MAX_REMEMBERED: usize = 256;
/// How often the worker re-checks what it runs: Bluetooth switched off stops
/// the watcher and the advertisement, and they come back on this tick.
const TICK: Duration = Duration::from_secs(2);
/// How often the adapter is looked for again (a dongle plugged in later).
const PROBE_INTERVAL: Duration = Duration::from_secs(30);
/// Bound for the setup calls (adapter lookup, access, publishing the service).
const SETUP_TIMEOUT: Duration = Duration::from_secs(10);
/// A guest that read the payload and is still connected this much later is
/// not a ReaMesh scanner (those leave right after the read). Windows offers
/// no way to drop it, but it drops a link once none of its services are in
/// use, so the service is published anew, which also brings the
/// advertisement back on adapters that pause it while a guest is connected.
const LINGER: Duration = Duration::from_secs(20);
/// The advertisement is started again at most this often after a guest
/// left. Windows advertises from a new random address each time, which a
/// scanner takes for a new host and reads again, so restarting after every
/// read would keep scanner and host reading each other in a loop.
const REARM_INTERVAL: Duration = Duration::from_secs(60);
/// A service that couldn't be published, or whose advertisement Windows
/// gave up on, is made anew this much later, not on every tick: each attempt
/// advertises from a new random address.
const ADV_RETRY: Duration = Duration::from_secs(10);
/// Guests followed at once; past that the oldest is let go.
const MAX_SESSIONS: usize = 8;

/// An adapter with the LE central and peripheral roles is present.
static SUPPORTED: AtomicBool = AtomicBool::new(false);
/// Radio access as nearby.rs codes it (0 undetermined … 3 allowed); asked
/// for only once the feature is in use, like the macOS permission.
static AUTH: AtomicI32 = AtomicI32::new(0);
/// The adapter's radio is switched off, in the settings or by a key.
static OFF: AtomicBool = AtomicBool::new(false);
static TX: OnceLock<Sender<Msg>> = OnceLock::new();

enum Msg {
    Scan(bool),
    Advertise(Option<Vec<u8>>),
    Seen(u64, BluetoothAddressType),
    Read(u64, Option<String>),
    /// A guest read the payload over this session.
    Served(GattSession),
    /// A guest's session ended.
    Closed,
}

pub fn init() {
    let (tx, rx) = channel();
    if TX.set(tx.clone()).is_err() {
        return;
    }
    let _ = std::thread::Builder::new().name("reamesh-ble".into()).spawn(move || {
        let mut w = Worker {
            tx,
            want_scan: false,
            watcher: None,
            payload: Arc::new(Mutex::new(None)),
            provider: None,
            readers: HashMap::new(),
            rearm: false,
            advertised_at: None,
            provider_made: None,
            provider_failed: Arc::new(AtomicBool::new(false)),
            last_read: HashMap::new(),
            connecting: HashSet::new(),
            probed: None,
            radio: None,
            access_checked: None,
        };
        loop {
            match rx.recv_timeout(TICK) {
                Ok(msg) => w.handle(msg),
                Err(std::sync::mpsc::RecvTimeoutError::Timeout) => {}
                Err(_) => return,
            }
            w.reconcile();
        }
    });
}

pub fn supported() -> bool {
    SUPPORTED.load(Ordering::Relaxed)
}

pub fn authorization() -> i32 {
    if supported() {
        AUTH.load(Ordering::Relaxed)
    } else {
        -1
    }
}

pub fn off() -> bool {
    supported() && OFF.load(Ordering::Relaxed)
}

pub fn advertise(payload: Option<&str>) {
    let data = payload.map(|p| p.as_bytes().to_vec()).filter(|d| !d.is_empty() && d.len() <= MAX_PAYLOAD);
    send(Msg::Advertise(data));
}

pub fn scan(on: bool) {
    send(Msg::Scan(on));
}

fn send(msg: Msg) {
    if let Some(tx) = TX.get() {
        let _ = tx.send(msg);
    }
}

struct Worker {
    tx: Sender<Msg>,
    // Scanner side.
    want_scan: bool,
    watcher: Option<BluetoothLEAdvertisementWatcher>,
    last_read: HashMap<u64, Instant>,
    connecting: HashSet<u64>,
    // Host side. Reads are answered from `payload`, so a re-host's new ports
    // are served without publishing the service again.
    payload: Arc<Mutex<Option<Vec<u8>>>>,
    provider: Option<GattServiceProvider>,
    /// Guests connected to the service, by device id, since their first read.
    readers: HashMap<String, Reader>,
    /// A guest left: advertise again. Some adapters stop advertising once a
    /// guest connects and Windows doesn't start again on its own, while the
    /// provider's status keeps reading `Started`.
    rearm: bool,
    /// When the advertisement was last started.
    advertised_at: Option<Instant>,
    /// When the service was last made (or tried to be).
    provider_made: Option<Instant>,
    /// Windows gave up on the current provider's advertisement.
    provider_failed: Arc<AtomicBool>,
    probed: Option<Instant>,
    /// The adapter's radio, whose state is read on every tick.
    radio: Option<Radio>,
    access_checked: Option<Instant>,
}

impl Worker {
    fn handle(&mut self, msg: Msg) {
        match msg {
            Msg::Scan(on) => self.want_scan = on,
            Msg::Advertise(data) => *self.payload.lock().unwrap_or_else(|e| e.into_inner()) = data,
            Msg::Seen(addr, kind) => self.seen(addr, kind),
            Msg::Read(addr, value) => {
                self.connecting.remove(&addr);
                if let (true, Some(v)) = (self.want_scan, value) {
                    super::on_found(&v);
                }
            }
            Msg::Served(session) => self.served(session),
            Msg::Closed => {
                self.readers.retain(|_, r| r.open());
                self.rearm = true;
            }
        }
    }

    /// Follow the session a guest read the payload over, to advertise again
    /// once it ends (or to end it, see LINGER).
    fn served(&mut self, session: GattSession) {
        if self.provider.is_none() {
            return;
        }
        let Some(id) = session.DeviceId().and_then(|d| d.Id()).ok().map(|id| id.to_string()) else { return };
        if self.readers.contains_key(&id) {
            return;
        }
        if self.readers.len() >= MAX_SESSIONS {
            if let Some(oldest) = self.readers.iter().min_by_key(|(_, r)| r.since).map(|(k, _)| k.clone()) {
                self.readers.remove(&oldest);
            }
        }
        let tx = self.tx.clone();
        let handler = TypedEventHandler::<GattSession, GattSessionStatusChangedEventArgs>::new(move |_, args| {
            if args.as_ref().and_then(|a| a.Status().ok()) == Some(GattSessionStatus::Closed) {
                let _ = tx.send(Msg::Closed);
            }
            Ok(())
        });
        let Ok(token) = session.SessionStatusChanged(&handler) else { return };
        let reader = Reader { session, since: Instant::now(), token };
        // Closed before the handler was in place: nothing will tell.
        if !reader.open() {
            self.rearm = true;
            return;
        }
        self.readers.insert(id, reader);
    }

    fn advertising(&self) -> bool {
        self.payload.lock().map(|p| p.is_some()).unwrap_or(false)
    }

    /// Bring the watcher and the advertisement in line with what is wanted.
    fn reconcile(&mut self) {
        if self.probed.is_none_or(|t| t.elapsed() >= PROBE_INTERVAL) {
            self.probed = Some(Instant::now());
            let (ok, radio) = probe();
            self.radio = radio;
            if SUPPORTED.swap(ok, Ordering::Relaxed) != ok {
                super::changed();
            }
        }
        // Only told, not acted on: what is wanted keeps being tried and works
        // again once the radio is back.
        let off = self
            .radio
            .as_ref()
            .and_then(|r| r.State().ok())
            .is_some_and(|s| s == RadioState::Off || s == RadioState::Disabled);
        if OFF.swap(off, Ordering::Relaxed) != off {
            super::changed();
        }
        let wanted = self.want_scan || self.advertising();
        if supported() && wanted && self.access_checked.is_none_or(|t| {
            AUTH.load(Ordering::Relaxed) != 3 && t.elapsed() >= Duration::from_secs(5)
        }) {
            self.access_checked = Some(Instant::now());
            let a = access();
            if AUTH.swap(a, Ordering::Relaxed) != a {
                super::changed();
            }
        }
        // Denied: out of the app's hands (undetermined still tries).
        let usable = supported() && matches!(AUTH.load(Ordering::Relaxed), 0 | 3);

        if usable && self.want_scan {
            let running = self.watcher.as_ref().and_then(|w| w.Status().ok()).is_some_and(|s| {
                s != BluetoothLEAdvertisementWatcherStatus::Stopped
                    && s != BluetoothLEAdvertisementWatcherStatus::Aborted
            });
            if !running {
                self.stop_watcher();
                self.watcher = self.start_watcher();
            }
        } else {
            self.stop_watcher();
        }

        if usable && self.advertising() {
            // Not `AdvertisementStatus`: with some adapters (MediaTek RZ616)
            // it reads `Aborted` from the start while the advertisement is on
            // the air, and `Started` after it went off. Only an abort that
            // comes with an error (`provider_failed`) counts.
            let running = self.provider.is_some() && !self.provider_failed.load(Ordering::Relaxed);
            let lingering = self.readers.values().any(|r| r.since.elapsed() >= LINGER);
            let retry = self.provider_made.is_none_or(|t| t.elapsed() >= ADV_RETRY);
            // A pending rearm waits out REARM_INTERVAL; a lingering guest
            // is dealt with right away.
            let rearm = self.rearm && self.advertised_at.is_none_or(|t| t.elapsed() >= REARM_INTERVAL);
            if (!running && retry) || lingering {
                self.stop_provider();
                self.provider = self.start_provider();
            } else if rearm {
                self.rearm = false;
                if !self.readvertise() {
                    self.stop_provider();
                    self.provider = self.start_provider();
                }
                self.advertised_at = Some(Instant::now());
            }
        } else {
            self.stop_provider();
        }
    }

    fn start_watcher(&self) -> Option<BluetoothLEAdvertisementWatcher> {
        let w = BluetoothLEAdvertisementWatcher::new().ok()?;
        w.SetScanningMode(BluetoothLEScanningMode::Active).ok()?;
        w.AdvertisementFilter().ok()?.Advertisement().ok()?.ServiceUuids().ok()?.Append(SERVICE).ok()?;
        let tx = self.tx.clone();
        let handler = TypedEventHandler::<BluetoothLEAdvertisementWatcher, BluetoothLEAdvertisementReceivedEventArgs>::new(
            move |_, args| {
                if let Some(a) = args.as_ref() {
                    let _ = tx.send(Msg::Seen(a.BluetoothAddress()?, a.BluetoothAddressType()?));
                }
                Ok(())
            },
        );
        w.Received(&handler).ok()?;
        w.Start().ok()?;
        Some(w)
    }

    fn stop_watcher(&mut self) {
        if let Some(w) = self.watcher.take() {
            let _ = w.Stop();
        }
    }

    fn start_provider(&mut self) -> Option<GattServiceProvider> {
        self.provider_made = Some(Instant::now());
        let failed = Arc::new(AtomicBool::new(false));
        self.provider_failed = failed.clone();
        let res = wait(GattServiceProvider::CreateAsync(SERVICE).ok()?, Instant::now() + SETUP_TIMEOUT)?;
        if res.Error().ok()? != BluetoothError::Success {
            return None;
        }
        let provider = res.ServiceProvider().ok()?;
        let params = GattLocalCharacteristicParameters::new().ok()?;
        params.SetCharacteristicProperties(GattCharacteristicProperties::Read).ok()?;
        params.SetReadProtectionLevel(GattProtectionLevel::Plain).ok()?;
        let made = wait(
            provider.Service().ok()?.CreateCharacteristicAsync(PAYLOAD, &params).ok()?,
            Instant::now() + SETUP_TIMEOUT,
        )?;
        if made.Error().ok()? != BluetoothError::Success {
            return None;
        }
        let (payload, tx) = (self.payload.clone(), self.tx.clone());
        let handler = TypedEventHandler::<GattLocalCharacteristic, GattReadRequestedEventArgs>::new(move |_, args| {
            let Some(args) = args.as_ref() else { return Ok(()) };
            if let Ok(session) = args.Session() {
                let _ = tx.send(Msg::Served(session));
            }
            let deferral = args.GetDeferral()?;
            let payload = payload.clone();
            args.GetRequestAsync()?.when(move |req| {
                if let Ok(req) = req {
                    let data = payload.lock().ok().and_then(|p| p.clone());
                    respond(&req, data.as_deref());
                }
                let _ = deferral.Complete();
            })
        });
        made.Characteristic().ok()?.ReadRequested(&handler).ok()?;
        let status = TypedEventHandler::<GattServiceProvider, GattServiceProviderAdvertisementStatusChangedEventArgs>::new(
            move |_, args| {
                if let Some(a) = args.as_ref() {
                    if a.Status()? == GattServiceProviderAdvertisementStatus::Aborted
                        && a.Error()? != BluetoothError::Success
                    {
                        failed.store(true, Ordering::Relaxed);
                    }
                }
                Ok(())
            },
        );
        provider.AdvertisementStatusChanged(&status).ok()?;
        provider.StartAdvertisingWithParameters(&advertising()?).ok()?;
        self.advertised_at = Some(Instant::now());
        Some(provider)
    }

    /// Advertise again with the service as it is; `false` when Windows
    /// refused, and the service is then made anew.
    fn readvertise(&mut self) -> bool {
        let Some(p) = &self.provider else { return false };
        let _ = p.StopAdvertising();
        advertising().is_some_and(|adv| p.StartAdvertisingWithParameters(&adv).is_ok())
    }

    fn stop_provider(&mut self) {
        // Let go of the guests first: a link whose services are all gone is
        // dropped by Windows.
        self.readers.clear();
        self.rearm = false;
        if let Some(p) = self.provider.take() {
            // Taken down on purpose (hosting ended, turned off): the next
            // one is made right away.
            self.provider_made = None;
            let _ = p.StopAdvertising();
        }
    }

    fn seen(&mut self, addr: u64, kind: BluetoothAddressType) {
        if !self.want_scan || self.connecting.contains(&addr) || self.connecting.len() >= MAX_CONNECTING {
            return;
        }
        if self.last_read.get(&addr).is_some_and(|t| t.elapsed() < REREAD_INTERVAL) {
            return;
        }
        if self.last_read.len() >= MAX_REMEMBERED {
            self.last_read.retain(|_, t| t.elapsed() < REREAD_INTERVAL);
            if self.last_read.len() >= MAX_REMEMBERED {
                self.last_read.clear();
            }
        }
        // Stamped before the attempt, so a host that fails to answer is
        // retried on the same schedule instead of on every advertisement.
        self.last_read.insert(addr, Instant::now());
        self.connecting.insert(addr);
        let tx = self.tx.clone();
        let spawned = std::thread::Builder::new().name("reamesh-ble-read".into()).spawn(move || {
            let _ = tx.send(Msg::Read(addr, read_payload(addr, kind)));
        });
        if spawned.is_err() {
            self.connecting.remove(&addr);
        }
    }
}

/// A guest's session to the service.
struct Reader {
    session: GattSession,
    since: Instant,
    token: i64,
}

impl Reader {
    fn open(&self) -> bool {
        self.session.SessionStatus().is_ok_and(|s| s == GattSessionStatus::Active)
    }
}

impl Drop for Reader {
    fn drop(&mut self) {
        let _ = self.session.RemoveSessionStatusChanged(self.token);
        let _ = self.session.Close();
    }
}

/// Connectable, with the service UUID and nothing else that names this
/// machine (Windows adds no local name). The UUID also goes out as the key of
/// a one-byte service data section: Windows doesn't promise to put the UUID
/// list itself in the advertisement, and a scanner matching on what it sees
/// on the air (BlueZ) then still finds the host.
fn advertising() -> Option<GattServiceProviderAdvertisingParameters> {
    let adv = GattServiceProviderAdvertisingParameters::new().ok()?;
    adv.SetIsConnectable(true).ok()?;
    adv.SetIsDiscoverable(true).ok()?;
    let w = DataWriter::new().ok()?;
    w.WriteByte(1).ok()?;
    adv.SetServiceData(&w.DetachBuffer().ok()?).ok()?;
    Some(adv)
}

/// Answer a read of the payload characteristic (long reads come with an
/// offset).
fn respond(req: &GattReadRequest, data: Option<&[u8]>) {
    let Some(data) = data else {
        let _ = req.RespondWithProtocolError(GattProtocolError::AttributeNotFound().unwrap_or(0x0A));
        return;
    };
    let offset = req.Offset().unwrap_or(0) as usize;
    if offset > data.len() {
        let _ = req.RespondWithProtocolError(GattProtocolError::InvalidOffset().unwrap_or(0x07));
        return;
    }
    let Ok(w) = DataWriter::new() else { return };
    if w.WriteBytes(&data[offset..]).is_ok() {
        if let Ok(buf) = w.DetachBuffer() {
            let _ = req.RespondWithValue(&buf);
        }
    }
}

/// Connect to a host that advertised the service and read its payload, all
/// within CONNECT_TIMEOUT.
fn read_payload(addr: u64, kind: BluetoothAddressType) -> Option<String> {
    let deadline = Instant::now() + CONNECT_TIMEOUT;
    let op = BluetoothLEDevice::FromBluetoothAddressWithBluetoothAddressTypeAsync(addr, kind).ok()?;
    let dev = wait(op, deadline)?;
    let out = read_device(&dev, deadline);
    // Closing every handle is what drops the connection.
    let _ = dev.Close();
    out
}

fn read_device(dev: &BluetoothLEDevice, deadline: Instant) -> Option<String> {
    // Uncached: a host that re-hosted published its service anew.
    let op = dev.GetGattServicesForUuidWithCacheModeAsync(SERVICE, BluetoothCacheMode::Uncached).ok()?;
    let res = wait(op, deadline)?;
    if res.Status().ok()? != GattCommunicationStatus::Success {
        return None;
    }
    let services = res.Services().ok()?;
    let mut out = None;
    for i in 0..services.Size().ok()? {
        let Ok(s) = services.GetAt(i) else { continue };
        if out.is_none() {
            out = read_service(&s, deadline);
        }
        let _ = s.Close();
    }
    out
}

fn read_service(s: &GattDeviceService, deadline: Instant) -> Option<String> {
    let op = s.GetCharacteristicsForUuidWithCacheModeAsync(PAYLOAD, BluetoothCacheMode::Uncached).ok()?;
    let res = wait(op, deadline)?;
    if res.Status().ok()? != GattCommunicationStatus::Success {
        return None;
    }
    let chars = res.Characteristics().ok()?;
    if chars.Size().ok()? == 0 {
        return None;
    }
    let c = chars.GetAt(0).ok()?;
    let read = wait(c.ReadValueWithCacheModeAsync(BluetoothCacheMode::Uncached).ok()?, deadline)?;
    if read.Status().ok()? != GattCommunicationStatus::Success {
        return None;
    }
    let buf = read.Value().ok()?;
    let n = buf.Length().ok()? as usize;
    if n == 0 || n > MAX_PAYLOAD {
        return None;
    }
    let mut v = vec![0u8; n];
    DataReader::FromBuffer(&buf).ok()?.ReadBytes(&mut v).ok()?;
    String::from_utf8(v).ok()
}

/// Whether there is an adapter that can both scan and advertise, and its radio.
fn probe() -> (bool, Option<Radio>) {
    let Some(a) = BluetoothAdapter::GetDefaultAsync().ok().and_then(|op| wait(op, Instant::now() + SETUP_TIMEOUT))
    else {
        return (false, None);
    };
    let ok = a.IsLowEnergySupported().unwrap_or(false)
        && a.IsPeripheralRoleSupported().unwrap_or(false)
        && a.IsCentralRoleSupported().unwrap_or(false);
    let radio = a.GetRadioAsync().ok().and_then(|op| wait(op, Instant::now() + SETUP_TIMEOUT));
    (ok, radio)
}

/// Radio access, coded as nearby.rs reads it: whether Windows lets this app
/// use the Bluetooth radio.
fn access() -> i32 {
    match Radio::RequestAccessAsync().ok().and_then(|op| wait(op, Instant::now() + SETUP_TIMEOUT)) {
        Some(RadioAccessStatus::Allowed) => 3,
        Some(RadioAccessStatus::DeniedByUser) => 2,
        Some(RadioAccessStatus::DeniedBySystem) => 1,
        _ => 0,
    }
}

/// Wait for a WinRT operation until `deadline`; cancel it past that.
fn wait<T: RuntimeType + Send + 'static>(op: IAsyncOperation<T>, deadline: Instant) -> Option<T> {
    let (tx, rx) = sync_channel(1);
    op.when(move |r| {
        let _ = tx.send(r);
    })
    .ok()?;
    match rx.recv_timeout(deadline.saturating_duration_since(Instant::now())) {
        Ok(r) => r.ok(),
        Err(_) => {
            let _ = op.Cancel();
            None
        }
    }
}

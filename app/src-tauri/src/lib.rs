// The ReaMesh app's Tauri backend stays thin: all session state lives in
// the REAPER extension, which the frontend talks to directly over the
// localhost control WebSocket. The backend only does what the webview can't:
// filesystem access for installing the bundled extension into REAPER's
// UserPlugins folder, and the native menu (Settings…).
use std::fs;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicU16, Ordering};
use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};

use tauri::path::BaseDirectory;
use tauri::{AppHandle, Manager};

#[cfg(target_os = "windows")]
mod overlay_panel_win;
#[cfg(not(any(target_os = "macos", target_os = "windows")))]
mod overlay_panel_linux;
mod copies;
mod links;
mod locales;
mod nearby;
mod updater;

/// The compatibility number this build speaks, mirrored from the core's
/// `PROTO` (rust/src/lib.rs; app/src/lib/version.test.ts checks the copies
/// agree). An update is restarted into mid-session only when its manifest
/// names the same number.
pub(crate) const PROTO: u32 = 8;

#[cfg(target_os = "macos")]
const PLUGIN_NAME: &str = "reaper_reamesh.dylib";
#[cfg(target_os = "windows")]
const PLUGIN_NAME: &str = "reaper_reamesh.dll";
#[cfg(not(any(target_os = "macos", target_os = "windows")))]
const PLUGIN_NAME: &str = "reaper_reamesh.so";

/// REAPER's default resource directory (where reaper.ini and UserPlugins
/// live). Portable installs keep it elsewhere: that's what the custom path
/// setting is for.
fn default_resource_dir() -> Option<PathBuf> {
    #[cfg(target_os = "macos")]
    {
        std::env::var_os("HOME")
            .map(|h| PathBuf::from(h).join("Library/Application Support/REAPER"))
    }
    #[cfg(target_os = "windows")]
    {
        std::env::var_os("APPDATA").map(|a| PathBuf::from(a).join("REAPER"))
    }
    #[cfg(not(any(target_os = "macos", target_os = "windows")))]
    {
        let native = std::env::var_os("HOME").map(|h| PathBuf::from(h).join(".config/REAPER"))?;
        let flatpak = flatpak_resource_dir();
        // The folder REAPER actually uses wins: one with REAPER's own files
        // first, then one that merely exists, the native one before the
        // Flatpak's each time. Both in use at once is the case for the
        // custom folder setting.
        let used = |d: &Path| d.join("reaper.ini").is_file() || d.join("REAPER.ini").is_file();
        let candidates = [Some(native.clone()), flatpak];
        candidates
            .iter()
            .flatten()
            .find(|d| used(d))
            .or_else(|| candidates.iter().flatten().find(|d| d.is_dir()))
            .cloned()
            .or(Some(native))
    }
}

/// The Flathub REAPER's app id. Its sandbox remaps XDG_CONFIG_HOME, so its
/// resource folder lives under ~/.var/app, and its /tmp is a private one.
#[cfg(not(any(target_os = "macos", target_os = "windows")))]
const FLATPAK_REAPER_ID: &str = "fm.reaper.Reaper";

#[cfg(not(any(target_os = "macos", target_os = "windows")))]
fn flatpak_resource_dir() -> Option<PathBuf> {
    std::env::var_os("HOME")
        .map(|h| PathBuf::from(h).join(".var/app").join(FLATPAK_REAPER_ID).join("config/REAPER"))
}

#[derive(serde::Serialize)]
#[serde(rename_all = "camelCase")]
struct ReaperStatus {
    /// The resource directory exists on disk.
    reaper_found: bool,
    /// It also looks like a real REAPER resource dir (reaper.ini or
    /// UserPlugins inside): used to warn on a suspicious custom pick.
    is_reaper_dir: bool,
    resource_path: String,
    user_plugins: String,
    installed: bool,
    /// Installed copy is byte-identical to the bundled one, or the newer
    /// build's copy pre-installed from a downloaded update.
    up_to_date: bool,
    /// Version of the pre-installed copy from a downloaded update, while it
    /// is newer than this app.
    preinstalled: Option<String>,
    /// The REAPER this folder belongs to, as "7.74", when that can be told
    /// without starting it.
    reaper_version: Option<String>,
}

fn resource_dir(custom_path: &Option<String>) -> Result<PathBuf, String> {
    match custom_path {
        Some(p) if !p.is_empty() => Ok(PathBuf::from(p)),
        _ => default_resource_dir().ok_or_else(|| "could not resolve home directory".into()),
    }
}

/// An error the webview has words for: the code in front picks the sentence,
/// the detail is for the log (and for `other`, which has no sentence).
fn coded(code: &str, detail: impl std::fmt::Display) -> String {
    format!("{code}: {detail}")
}

/// What kept a file from being written.
fn write_error(e: &std::io::Error) -> &'static str {
    use std::io::ErrorKind;
    match e.kind() {
        ErrorKind::PermissionDenied | ErrorKind::ReadOnlyFilesystem => "no_permission",
        ErrorKind::NotFound => "folder_gone",
        _ => "other",
    }
}

fn bundled_plugin(app: &AppHandle) -> Result<PathBuf, String> {
    app.path()
        .resolve(PLUGIN_NAME, BaseDirectory::Resource)
        .map_err(|e| e.to_string())
}

/// The custom REAPER folder override is persisted backend-side (not in the
/// webview's localStorage) so every window and the backend
/// share one source of truth. Absent file = use the default location.
fn custom_path_file(app: &AppHandle) -> Option<PathBuf> {
    app.path()
        .app_config_dir()
        .ok()
        .map(|d| d.join("reaper_path"))
}

fn load_custom_path(app: &AppHandle) -> Option<String> {
    let p = custom_path_file(app)?;
    let s = fs::read_to_string(p).ok()?;
    let s = s.trim();
    if s.is_empty() {
        None
    } else {
        Some(s.to_string())
    }
}

fn store_custom_path(app: &AppHandle, path: Option<String>) -> Result<(), String> {
    let p = custom_path_file(app).ok_or("could not resolve config directory")?;
    match path {
        Some(v) if !v.is_empty() => {
            // Only an existing folder, stored as its canonical absolute path
            // (no relative or `..` forms that resolve elsewhere later).
            let dir = fs::canonicalize(&v).map_err(|e| coded("folder_gone", e))?;
            if !dir.is_dir() {
                return Err(coded("folder_gone", "not a folder"));
            }
            if let Some(parent) = p.parent() {
                fs::create_dir_all(parent).map_err(|e| coded("other", e))?;
            }
            fs::write(&p, plain_path(&dir).as_bytes()).map_err(|e| coded("other", e))
        }
        _ => {
            let _ = fs::remove_file(&p);
            Ok(())
        }
    }
}

/// Windows canonicalizes to the verbatim `\\?\C:\…` form; keep the ordinary
/// drive path the rest of the app (and the user) expects.
fn plain_path(dir: &Path) -> String {
    let dir = dir.to_string_lossy().into_owned();
    match dir.strip_prefix(r"\\?\") {
        Some(rest) if !rest.starts_with(r"UNC\") => rest.to_string(),
        _ => dir,
    }
}

fn files_equal(a: &Path, b: &Path) -> bool {
    match (fs::read(a), fs::read(b)) {
        (Ok(x), Ok(y)) => x == y,
        _ => false,
    }
}

// ---------- language ----------
//
// The languages are the JSON files in ../src/locales (see locales.rs). The
// preference ("system" or a language code) is persisted backend-side (like the
// REAPER folder) so the webview and the backend share one source of truth;
// "system" resolves through the device locale and falls back to English.

/// The code of a shipped language.
type Lang = &'static str;

fn lang_file(app: &AppHandle) -> Option<PathBuf> {
    app.path().app_config_dir().ok().map(|d| d.join("language"))
}

/// The stored preference: "system" (default) or a shipped language's code.
fn load_lang_pref(app: &AppHandle) -> String {
    let stored = lang_file(app)
        .and_then(|p| fs::read_to_string(p).ok())
        .map(|s| s.trim().to_string());
    stored
        .as_deref()
        .and_then(locales::code)
        .unwrap_or("system")
        .into()
}

fn store_lang_pref(app: &AppHandle, pref: &str) {
    let Some(p) = lang_file(app) else { return };
    if let Some(parent) = p.parent() {
        let _ = fs::create_dir_all(parent);
    }
    let _ = fs::write(p, pref);
}

// Settings → Relay: the pasted relay codes, one per line, in `relays` next to
// the other prefs. The codes carry access keys, so the file is owner-only. The
// webview validates them and hands them to the extension; this only stores
// them.

/// Most codes kept (the extension uses up to three).
const RELAYS_MAX: usize = 3;
const RELAY_CODE_MAX: usize = 1024;

fn relays_file(app: &AppHandle) -> Option<PathBuf> {
    app.path().app_config_dir().ok().map(|d| d.join("relays"))
}

#[tauri::command]
fn get_relays(app: AppHandle) -> Vec<String> {
    relays_file(&app)
        .and_then(|p| fs::read_to_string(p).ok())
        .map(|s| {
            s.lines()
                .map(str::trim)
                .filter(|l| l.starts_with("reamesh://relay/") && l.len() <= RELAY_CODE_MAX)
                .take(RELAYS_MAX)
                .map(str::to_string)
                .collect()
        })
        .unwrap_or_default()
}

#[tauri::command]
fn set_relays(app: AppHandle, codes: Vec<String>) -> Result<(), String> {
    let Some(p) = relays_file(&app) else { return Err("no config folder".into()) };
    let body: Vec<&str> = codes
        .iter()
        .map(|c| c.trim())
        .filter(|c| c.starts_with("reamesh://relay/") && c.len() <= RELAY_CODE_MAX && !c.contains('\n'))
        .take(RELAYS_MAX)
        .collect();
    if let Some(parent) = p.parent() {
        let _ = fs::create_dir_all(parent);
    }
    if body.is_empty() {
        let _ = fs::remove_file(&p);
    } else {
        write_private(&p, &body.join("\n")).map_err(|e| e.to_string())?;
    }
    use tauri::Emitter;
    let _ = app.emit("relays-changed", ());
    Ok(())
}

/// Write a file only its owner can read (the relay codes hold access keys).
fn write_private(p: &Path, body: &str) -> std::io::Result<()> {
    #[cfg(unix)]
    {
        use std::io::Write as _;
        use std::os::unix::fs::OpenOptionsExt as _;
        let mut f = fs::OpenOptions::new().write(true).create(true).truncate(true).mode(0o600).open(p)?;
        // An older file keeps its mode through `open`; tighten it either way.
        use std::os::unix::fs::PermissionsExt as _;
        fs::set_permissions(p, fs::Permissions::from_mode(0o600))?;
        f.write_all(body.as_bytes())
    }
    #[cfg(not(unix))]
    {
        // The per-user AppData folder is already private to the account.
        fs::write(p, body)
    }
}

// Overlay visibility toggles, persisted backend-side as a small bitmask so the
// main window and the overlay webview share one source of truth.
// Bits: roster=1, tint=2 (must match overlaySettings.ts). Bit 2 was the retired "activity feed" toggle, reused for
// the locked-item tint so existing installs keep it on without a migration.
// Bit 4 is "remember HUD position" (it was the retired peer-playheads toggle,
// on by default, so existing installs start with it on as well). Bit 16 is set
// when the HUD is switched off altogether (inverted so existing installs keep
// it on); the webview just stops opening the window. Bits 8, 32 and 64 are set
// when the project's notes are hidden in REAPER, when other people's cursors
// are, and when ours is not shared (inverted the same way). Bit 128 is set when
// the rosters show only track numbers.
const OVERLAY_ALL: u8 = 0b1111_1111;
const OVERLAY_REMEMBER_POS: u8 = 0b100;
/// Fresh install: HUD shown, every toggle on.
const OVERLAY_DEFAULT: u8 = 0b111;

/// Hand the "remember HUD position" toggle to the native panel layer.
fn sync_overlay_remember(app: &AppHandle, mask: u8) {
    let on = mask & OVERLAY_REMEMBER_POS != 0;
    #[cfg(target_os = "macos")]
    {
        let _ = app;
        native_overlay::set_remember(on);
    }
    #[cfg(target_os = "windows")]
    {
        let path = app.path().app_config_dir().ok().map(|d| d.join("overlay-pos"));
        overlay_panel_win::set_remember(path, on);
    }
    #[cfg(not(any(target_os = "macos", target_os = "windows")))]
    {
        let path = app.path().app_config_dir().ok().map(|d| d.join("overlay-pos"));
        overlay_panel_linux::set_remember(path, on);
    }
}

fn overlay_file(app: &AppHandle) -> Option<PathBuf> {
    app.path().app_config_dir().ok().map(|d| d.join("overlay"))
}

fn load_overlay(app: &AppHandle) -> u8 {
    overlay_file(app)
        .and_then(|p| fs::read_to_string(p).ok())
        .and_then(|s| s.trim().parse::<u8>().ok())
        .map(|m| m & OVERLAY_ALL)
        .unwrap_or(OVERLAY_DEFAULT)
}

fn store_overlay(app: &AppHandle, mask: u8) {
    let Some(p) = overlay_file(app) else { return };
    if let Some(parent) = p.parent() {
        let _ = fs::create_dir_all(parent);
    }
    let _ = fs::write(p, (mask & OVERLAY_ALL).to_string());
}

/// Persist the overlay toggles and tell every webview (the overlay, the main
/// window and, on macOS, the Settings window) so they re-render.
fn apply_overlay(app: &AppHandle, mask: u8) {
    let mask = mask & OVERLAY_ALL;
    store_overlay(app, mask);
    sync_overlay_remember(app, mask);
    use tauri::Emitter;
    let _ = app.emit("overlay-settings-changed", mask);
}

/// What this binary was built from, for the About section of the Windows
/// Settings screen (macOS shows the same in its native About window).
#[derive(serde::Serialize)]
#[serde(rename_all = "camelCase")]
struct BuildInfo {
    commit: &'static str,
    /// Unix seconds, 0 when unknown.
    build_time: u64,
    release: bool,
}

#[tauri::command]
fn build_info() -> BuildInfo {
    BuildInfo {
        commit: env!("REAMESH_COMMIT"),
        build_time: env!("REAMESH_BUILD_TIME").parse().unwrap_or(0),
        release: !cfg!(debug_assertions),
    }
}

#[tauri::command]
fn get_overlay_settings(app: AppHandle) -> u8 {
    load_overlay(&app)
}

#[tauri::command]
fn set_overlay_settings(app: AppHandle, mask: u8) {
    apply_overlay(&app, mask);
}

// ---------- auto-install ----------
//
// The first install is always the user's click (onboarding or Settings). Once
// the extension is in UserPlugins it is kept current automatically: on app
// launch and after the REAPER folder changes. "Up to date" is a byte
// comparison against the bundled copy, so an app update also updates the
// extension: the two release together and must match (see `PROTO`). There is
// no switch for it any more; the only state is "the user removed it", set by
// Remove so it stays removed and cleared again by an explicit install.
fn auto_install_file(app: &AppHandle) -> Option<PathBuf> {
    app.path()
        .app_config_dir()
        .ok()
        .map(|d| d.join("auto_install"))
}

/// Default on: absent file (fresh install) or anything but an explicit off flag.
fn load_auto_install(app: &AppHandle) -> bool {
    auto_install_file(app)
        .and_then(|p| fs::read_to_string(p).ok())
        .map(|s| !matches!(s.trim(), "0" | "false"))
        .unwrap_or(true)
}

fn store_auto_install(app: &AppHandle, enabled: bool) {
    let Some(p) = auto_install_file(app) else {
        return;
    };
    if let Some(parent) = p.parent() {
        let _ = fs::create_dir_all(parent);
    }
    let _ = fs::write(p, if enabled { "1" } else { "0" });
}

/// Update an installed extension that is stale, unless the user removed it.
/// Never installs where there is no copy yet: that is the onboarding's (or
/// Settings') install button. Best-effort and silent.
pub(crate) fn maybe_auto_install(app: &AppHandle) {
    if !load_auto_install(app) {
        return;
    }
    let custom = load_custom_path(app);
    let Ok(st) = compute_status(app, &custom) else {
        return;
    };
    // This app has caught up with a pre-installed copy (or it was replaced).
    if st.preinstalled.is_none() {
        clear_preinstalled(app);
    }
    // Only auto-install into a recognized REAPER resource folder.
    // The manual install button also accepts unrecognized folders.
    if st.reaper_found && st.is_reaper_dir && st.installed && !st.up_to_date {
        if do_install(app, &custom).is_ok() {
            // The installed file changed, but a running REAPER still uses
            // the copy loaded at startup. Notify the frontend to request a restart.
            use tauri::Emitter;
            let _ = app.emit("extension-installed", ());
        }
    }
}

fn device_lang() -> Lang {
    sys_locale::get_locales()
        .find_map(|l| locales::match_tag(&l))
        .unwrap_or(locales::FALLBACK)
}

fn resolved_lang(app: &AppHandle) -> Lang {
    locales::code(&load_lang_pref(app)).unwrap_or_else(device_lang)
}

/// A message of the shared string tables, for the native side (menu, quit
/// dialog, About window).
fn tr(lang: Lang, key: &str) -> &'static str {
    locales::text(lang, key)
}

#[tauri::command]
fn get_language(app: AppHandle) -> String {
    load_lang_pref(&app)
}

#[tauri::command]
fn set_language(app: AppHandle, pref: String) {
    apply_language(&app, &pref);
}

/// Persist the preference, rebuild the (localized) native menu, and tell every
/// webview window so the UI re-renders.
fn apply_language(app: &AppHandle, pref: &str) {
    let pref = locales::code(pref).unwrap_or("system");
    store_lang_pref(app, pref);
    #[cfg(target_os = "macos")]
    {
        let app2 = app.clone();
        let _ = app.run_on_main_thread(move || {
            if let Err(e) = build_menu(&app2) {
                eprintln!("rebuilding menu failed: {e}");
            }
            if let Some(win) = app2.get_webview_window("settings") {
                let _ = win.set_title(settings_title(resolved_lang(&app2)));
            }
        });
    }
    use tauri::Emitter;
    let _ = app.emit("language-changed", load_lang_pref(app));
}

/// REAPER keeps its settings in this folder.
fn has_reaper_ini(dir: &Path) -> bool {
    dir.join("reaper.ini").is_file() || dir.join("REAPER.ini").is_file()
}

fn compute_status(app: &AppHandle, custom_path: &Option<String>) -> Result<ReaperStatus, String> {
    let dir = resource_dir(custom_path)?;
    let user_plugins = dir.join("UserPlugins");
    let dest = user_plugins.join(PLUGIN_NAME);
    let installed = dest.is_file();
    let preinstalled = if installed { preinstalled_newer(app, &dest) } else { None };
    let up_to_date = installed
        && (preinstalled.is_some()
            || bundled_plugin(app)
                .map(|src| files_equal(&src, &dest))
                .unwrap_or(false));
    Ok(ReaperStatus {
        reaper_found: dir.is_dir(),
        // Deliberately NOT `user_plugins.is_dir()`: do_install creates that
        // folder, so counting it would make any directory we have written into
        // look like a REAPER folder from then on: permanently suppressing the
        // "this isn't a REAPER folder" warning for exactly the folder that
        // needed it. Only REAPER's own artefacts count.
        is_reaper_dir: has_reaper_ini(&dir)
            || dir.join("reaper.exe").is_file()
            || dir.join("reaper-vstplugins64.ini").is_file()
            || dir.join("reaper-kb.ini").is_file(),
        resource_path: dir.to_string_lossy().into_owned(),
        user_plugins: user_plugins.to_string_lossy().into_owned(),
        installed,
        up_to_date,
        preinstalled,
        reaper_version: reaper_version(&dir),
    })
}

fn do_install(app: &AppHandle, custom_path: &Option<String>) -> Result<ReaperStatus, String> {
    let dir = resource_dir(custom_path)?;
    if !dir.is_dir() {
        return Err(coded("folder_gone", dir.display()));
    }
    let src = bundled_plugin(app)?;
    if !src.is_file() {
        return Err(coded("app_incomplete", src.display()));
    }
    let user_plugins = dir.join("UserPlugins");
    fs::create_dir_all(&user_plugins)
        .map_err(|e| coded(write_error(&e), format!("{}: {e}", user_plugins.display())))?;
    place_plugin(&user_plugins, |tmp| fs::copy(&src, tmp).map(|_| ()))?;
    clear_preinstalled(app);
    compute_status(app, custom_path)
}

/// Put a new extension file in place: `write` fills a temp file, which is
/// then renamed over the installed one so a running REAPER never loads a
/// half-written file.
fn place_plugin(
    user_plugins: &Path,
    write: impl FnOnce(&Path) -> std::io::Result<()>,
) -> Result<(), String> {
    let dest = user_plugins.join(PLUGIN_NAME);
    let tmp = user_plugins.join(format!(".{PLUGIN_NAME}.tmp"));
    write(&tmp).map_err(|e| coded(write_error(&e), e))?;
    // A copy keeps the source's timestamp. Stamp it with the install time
    // instead: `extension_stale` compares it with REAPER's start to tell
    // whether a running REAPER already loaded this copy.
    if let Ok(f) = fs::File::options().write(true).open(&tmp) {
        let _ = f.set_modified(SystemTime::now());
    }
    // Try the plain rename first: on macOS it always works, and on Windows it
    // works whenever REAPER isn't holding the old copy, which avoids the
    // displacement dance (and its leftovers) entirely.
    if let Err(first) = fs::rename(&tmp, &dest) {
        let parked = displace_loaded_plugin(user_plugins, &dest);
        if let Err(second) = fs::rename(&tmp, &dest) {
            // The working extension has already been moved aside at this point.
            // Leaving it there would mean an *update* had uninstalled ReaMesh,
            // so put it back before reporting the failure.
            if let Some(parked) = parked {
                let _ = fs::rename(&parked, &dest);
            }
            let _ = fs::remove_file(&tmp);
            // The folder took the temp file, so on Windows it is the old copy
            // that can't be replaced: a REAPER holds it.
            let code = if cfg!(target_os = "windows") { "in_use" } else { write_error(&second) };
            return Err(coded(code, format!("{second} (and: {first})")));
        }
    }
    Ok(())
}

// ---------- pre-install from a downloaded update ----------
//
// An update downloads in the background and is installed when the user
// restarts the app, which then installs its own extension. A REAPER started
// in between would load the old extension and want another restart after the
// app's. So the update's extension (a separately signed release asset, see
// updater.rs) goes in as soon as no REAPER has ReaMesh loaded. A marker
// remembers that copy, so this older app neither puts its own copy back at
// its next launch nor calls the newer one out of date.

fn preinstall_marker(app: &AppHandle) -> Option<PathBuf> {
    app.path()
        .app_config_dir()
        .ok()
        .map(|d| d.join("ext_preinstalled"))
}

fn clear_preinstalled(app: &AppHandle) {
    if let Some(p) = preinstall_marker(app) {
        let _ = fs::remove_file(p);
    }
}

/// Size and modification time identify the file a pre-install wrote: any
/// later replacement (an install, a manual copy) changes the time.
fn file_stamp(path: &Path) -> Option<(u64, u128)> {
    let m = fs::metadata(path).ok()?;
    let t = m.modified().ok()?.duration_since(UNIX_EPOCH).ok()?.as_nanos();
    Some((m.len(), t))
}

/// The version of the pre-installed copy, while `dest` is still that copy and
/// it belongs to a newer build than this app.
fn preinstalled_newer(app: &AppHandle, dest: &Path) -> Option<String> {
    let text = fs::read_to_string(preinstall_marker(app)?).ok()?;
    let mut lines = text.lines();
    let version = lines.next()?;
    let len: u64 = lines.next()?.parse().ok()?;
    let time: u128 = lines.next()?.parse().ok()?;
    if file_stamp(dest)? != (len, time) {
        return None;
    }
    let newer = semver::Version::parse(version).ok()? > app.package_info().version;
    newer.then(|| version.to_string())
}

/// Some REAPER has the extension loaded: its control server answers on one of
/// the ports, or it is up but couldn't get one.
fn extension_loaded() -> bool {
    let listening = (47415..=47418u16).any(|port| {
        let addr = std::net::SocketAddr::from(([127, 0, 0, 1], port));
        std::net::TcpStream::connect_timeout(&addr, Duration::from_millis(250)).is_ok()
    });
    listening || port_trouble()
}

/// Install a downloaded update's extension (`bytes`, from release `version`)
/// unless a REAPER still has ReaMesh loaded. Returns false to be asked again
/// later; true once it is in place or there is nothing to do (the user
/// removed the extension or never installed it, no REAPER folder, already
/// that copy).
pub(crate) fn preinstall_extension(app: &AppHandle, version: &str, bytes: &[u8]) -> bool {
    if !load_auto_install(app) {
        return true;
    }
    let custom = load_custom_path(app);
    let Ok(st) = compute_status(app, &custom) else {
        return true;
    };
    if !(st.reaper_found && st.is_reaper_dir && st.installed) {
        return true;
    }
    let user_plugins = PathBuf::from(&st.user_plugins);
    let dest = user_plugins.join(PLUGIN_NAME);
    if fs::read(&dest).map(|b| b == bytes).unwrap_or(false) {
        return true;
    }
    if extension_loaded() {
        return false;
    }
    if fs::create_dir_all(&user_plugins).is_err() {
        return true;
    }
    if let Err(e) = place_plugin(&user_plugins, |tmp| fs::write(tmp, bytes)) {
        eprintln!("[reamesh] pre-installing the update's extension: {e}");
        return false;
    }
    if let (Some(marker), Some((len, time))) = (preinstall_marker(app), file_stamp(&dest)) {
        if let Some(parent) = marker.parent() {
            let _ = fs::create_dir_all(parent);
        }
        let _ = fs::write(marker, format!("{version}\n{len}\n{time}\n"));
    }
    use tauri::Emitter;
    let _ = app.emit("extension-installed", ());
    true
}

/// Remove the installed extension (and any displaced copies). Best-effort on
/// the main file: Windows won't delete a DLL a running REAPER has loaded, so
/// fall back to parking it under a name REAPER never loads: it goes away on
/// the next install's sweep, and REAPER stops loading it at the next restart
/// either way.
fn do_remove(app: &AppHandle, custom_path: &Option<String>) -> Result<ReaperStatus, String> {
    let dir = resource_dir(custom_path)?;
    let user_plugins = dir.join("UserPlugins");
    let dest = user_plugins.join(PLUGIN_NAME);
    if dest.is_file() && fs::remove_file(&dest).is_err() {
        displace_loaded_plugin(&user_plugins, &dest);
    }
    sweep_displaced(&user_plugins);
    clear_preinstalled(app);
    compute_status(app, custom_path)
}

/// Remove the extension and stop auto-install from putting it back on the
/// next launch (until the user installs it again).
fn apply_remove(app: &AppHandle) -> Result<ReaperStatus, String> {
    store_auto_install(app, false);
    do_remove(app, &load_custom_path(app))
}

#[tauri::command]
fn remove_extension(app: AppHandle) -> Result<ReaperStatus, String> {
    let st = apply_remove(&app);
    reaper_config_changed(&app);
    st
}

/// Delete parked copies REAPER has since let go of.
fn sweep_displaced(user_plugins: &Path) {
    for entry in fs::read_dir(user_plugins).into_iter().flatten().flatten() {
        let name = entry.file_name();
        if name.to_string_lossy().starts_with(&format!(".{PLUGIN_NAME}.old-")) {
            let _ = fs::remove_file(entry.path());
        }
    }
}

/// Windows cannot replace a loaded DLL. Rename the old copy to a name REAPER
/// ignores, then install the new file under the expected name. REAPER keeps
/// using the old code until restart, and stale copies are removed later.
///
/// No-op on macOS and Linux: replacing a loaded library there is just a normal
/// rename. Returns where the old copy was parked, so a failed install can put
/// it back.
#[cfg(target_os = "windows")]
fn displace_loaded_plugin(user_plugins: &Path, dest: &Path) -> Option<PathBuf> {
    sweep_displaced(user_plugins);
    if !dest.exists() {
        return None;
    }
    for n in 0..64 {
        let stale = user_plugins.join(format!(".{PLUGIN_NAME}.old-{n}"));
        if stale.exists() {
            continue; // still held by a running REAPER from an earlier update
        }
        return fs::rename(dest, &stale).ok().map(|_| stale);
    }
    None
}

#[cfg(not(target_os = "windows"))]
fn displace_loaded_plugin(_user_plugins: &Path, dest: &Path) -> Option<PathBuf> {
    // Replacing a loaded library is a plain rename here: the running REAPER
    // keeps the file it mapped. Nothing to displace.
    let _ = dest;
    None
}

/// REAPER's default "Path to save media files" for new projects, as saved
/// with "Save as default project settings" (`projdefrecpath` in the [REAPER]
/// section of reaper.ini); `None` when it isn't set or can't be read. Settings
/// shows it under "As in REAPER", so no running REAPER is needed for it.
#[tauri::command]
fn reaper_media_default(app: AppHandle) -> Option<String> {
    let dir = resource_dir(&load_custom_path(&app)).ok()?;
    let bytes = fs::read(dir.join("reaper.ini")).ok()?;
    let text = String::from_utf8_lossy(&bytes);
    let mut in_reaper = false;
    for line in text.lines() {
        let line = line.trim_end_matches('\r');
        if line.starts_with('[') {
            in_reaper = line.eq_ignore_ascii_case("[REAPER]");
            continue;
        }
        if let Some(v) = line.strip_prefix("projdefrecpath=").filter(|_| in_reaper) {
            let v = v.trim();
            return (!v.is_empty()).then(|| v.to_string());
        }
    }
    None
}

#[tauri::command]
fn reaper_status(app: AppHandle) -> Result<ReaperStatus, String> {
    compute_status(&app, &load_custom_path(&app))
}

/// When the process `pid` started; `None` if it can't be read.
#[cfg(target_os = "macos")]
fn process_started(pid: u32) -> Option<SystemTime> {
    use std::ffi::c_void;
    // `struct proc_bsdinfo` from <sys/proc_info.h>, down to the start time.
    #[repr(C)]
    struct ProcBsdInfo {
        _ids: [u32; 12],
        _comm: [u8; 16],
        _name: [u8; 32],
        _misc: [u32; 6],
        start_sec: u64,
        start_usec: u64,
    }
    extern "C" {
        fn proc_pidinfo(pid: i32, flavor: i32, arg: u64, buf: *mut c_void, size: i32) -> i32;
    }
    const PROC_PIDTBSDINFO: i32 = 3;
    let mut info: ProcBsdInfo = unsafe { std::mem::zeroed() };
    let size = std::mem::size_of::<ProcBsdInfo>() as i32;
    let n = unsafe {
        proc_pidinfo(pid as i32, PROC_PIDTBSDINFO, 0, &mut info as *mut _ as *mut c_void, size)
    };
    if n != size {
        return None;
    }
    Some(UNIX_EPOCH + Duration::from_micros(info.start_sec * 1_000_000 + info.start_usec))
}

#[cfg(target_os = "windows")]
fn process_started(pid: u32) -> Option<SystemTime> {
    use windows::Win32::Foundation::{CloseHandle, FILETIME};
    use windows::Win32::System::Threading::{
        GetProcessTimes, OpenProcess, PROCESS_QUERY_LIMITED_INFORMATION,
    };
    let handle = unsafe { OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, false, pid) }.ok()?;
    let mut created = FILETIME::default();
    let (mut exited, mut kernel, mut user) = (created, created, created);
    let ok = unsafe { GetProcessTimes(handle, &mut created, &mut exited, &mut kernel, &mut user) };
    let _ = unsafe { CloseHandle(handle) };
    ok.ok()?;
    // A process that has exited can still be opened while someone holds a
    // handle to it; its exit time is set then. It no longer runs.
    if exited.dwHighDateTime != 0 || exited.dwLowDateTime != 0 {
        return None;
    }
    // 100ns ticks since 1601-01-01.
    let ticks = ((created.dwHighDateTime as u64) << 32) | created.dwLowDateTime as u64;
    let unix = ticks.checked_sub(116_444_736_000_000_000)?;
    Some(UNIX_EPOCH + Duration::from_nanos(unix * 100))
}

/// Linux: the start time in `/proc/<pid>/stat` counts clock ticks since boot,
/// and `/proc/stat` has the boot time.
#[cfg(not(any(target_os = "macos", target_os = "windows")))]
fn process_started(pid: u32) -> Option<SystemTime> {
    let stat = fs::read_to_string(format!("/proc/{pid}/stat")).ok()?;
    let boot = fs::read_to_string("/proc/stat").ok()?;
    let ticks_per_sec = unsafe { libc::sysconf(libc::_SC_CLK_TCK) };
    process_started_from(&stat, &boot, u64::try_from(ticks_per_sec).ok()?)
}

/// `stat`: field 22 is the start time in ticks. The process name (field 2)
/// may itself contain spaces and parentheses, so fields count from the last
/// `)`. `boot`: the `btime <unix seconds>` line.
#[cfg(any(test, not(any(target_os = "macos", target_os = "windows"))))]
fn process_started_from(stat: &str, boot: &str, ticks_per_sec: u64) -> Option<SystemTime> {
    let after_name = &stat[stat.rfind(')')? + 1..];
    let ticks: u64 = after_name.split_ascii_whitespace().nth(19)?.parse().ok()?;
    let btime: u64 = boot
        .lines()
        .find_map(|l| l.strip_prefix("btime "))?
        .trim()
        .parse()
        .ok()?;
    if ticks_per_sec == 0 {
        return None;
    }
    let since_boot = Duration::from_millis(ticks.checked_mul(1000)? / ticks_per_sec);
    Some(UNIX_EPOCH + Duration::from_secs(btime) + since_boot)
}

/// The pid of the REAPER whose extension reported `pid`, as this app sees it.
/// A sandboxed REAPER (Flatpak) runs in its own pid namespace and reports its
/// pid there (often 2, which on the host is a kernel thread): find the host
/// process whose innermost namespace pid is that one and which is a REAPER.
/// None when that is ambiguous (several sandboxed REAPERs with the same inner
/// pid) or nothing matches.
#[cfg(not(any(target_os = "macos", target_os = "windows")))]
fn host_pid(pid: u32) -> Option<u32> {
    let is_reaper = |p: u32| {
        fs::read_to_string(format!("/proc/{p}/comm")).is_ok_and(|c| c.trim() == "reaper")
    };
    if pid != 0 && is_reaper(pid) {
        return Some(pid);
    }
    let mut found = None;
    for entry in fs::read_dir("/proc").ok()?.flatten() {
        let Some(p) = entry.file_name().to_str().and_then(|s| s.parse::<u32>().ok()) else {
            continue;
        };
        let Ok(status) = fs::read_to_string(format!("/proc/{p}/status")) else {
            continue;
        };
        if inner_pid(&status) == Some(pid) && p != pid && is_reaper(p) {
            if found.is_some() {
                return None;
            }
            found = Some(p);
        }
    }
    found
}

#[cfg(any(target_os = "macos", target_os = "windows"))]
fn host_pid(pid: u32) -> Option<u32> {
    Some(pid)
}

/// The innermost namespace pid from a `/proc/<pid>/status` (the last number
/// of its `NSpid:` line), when the process lives in a nested pid namespace.
#[cfg(any(test, not(any(target_os = "macos", target_os = "windows"))))]
fn inner_pid(status: &str) -> Option<u32> {
    let line = status.lines().find_map(|l| l.strip_prefix("NSpid:"))?;
    let pids: Vec<u32> = line.split_ascii_whitespace().filter_map(|n| n.parse().ok()).collect();
    (pids.len() >= 2).then(|| *pids.last().unwrap())
}

/// The REAPER running as `pid` loaded its extension before the installed file
/// was last replaced, so it still runs the previous copy and needs a restart.
/// REAPER loads plugins only at startup, so "installed after REAPER started"
/// is exactly that; a REAPER started after the install already has the new one.
#[tauri::command]
fn extension_stale(app: AppHandle, pid: u32) -> bool {
    let Ok(dir) = resource_dir(&load_custom_path(&app)) else {
        return false;
    };
    let installed = fs::metadata(dir.join("UserPlugins").join(PLUGIN_NAME))
        .and_then(|m| m.modified())
        .ok();
    let started = host_pid(pid).and_then(process_started);
    match (installed, started) {
        (Some(installed), Some(started)) => installed > started,
        _ => false,
    }
}

#[tauri::command]
fn install_extension(app: AppHandle) -> Result<ReaperStatus, String> {
    let st = do_install(&app, &load_custom_path(&app))?;
    // An explicit install undoes an earlier Remove: keep it current again.
    store_auto_install(&app, true);
    // A running REAPER keeps the copy it loaded at startup: the webview shows
    // its "restart REAPER" banner for a manual install too.
    use tauri::Emitter;
    let _ = app.emit("extension-installed", ());
    Ok(st)
}

/// Copy a string out of a native call that writes a path or a label as UTF-8
/// and returns whether there is one.
#[cfg(target_os = "macos")]
fn native_string(fill: impl FnOnce(*mut std::ffi::c_char, i32) -> i32) -> Option<String> {
    let mut buf = [0u8; 4096];
    if fill(buf.as_mut_ptr().cast(), buf.len() as i32) == 0 {
        return None;
    }
    std::ffi::CStr::from_bytes_until_nul(&buf).ok()?.to_str().ok().map(str::to_string)
}

/// Locate REAPER.app: a portable install keeps it next to its resource folder,
/// others are in one of the two Applications folders, and wherever else it
/// lies, macOS knows it by its bundle id.
#[cfg(target_os = "macos")]
fn reaper_executable(resource_dir: &Path) -> Option<PathBuf> {
    extern "C" {
        fn reamesh_find_reaper(out: *mut std::ffi::c_char, cap: i32) -> i32;
    }
    let mut candidates = vec![resource_dir.join("REAPER.app"), PathBuf::from("/Applications/REAPER.app")];
    if let Some(home) = std::env::var_os("HOME") {
        candidates.push(PathBuf::from(home).join("Applications/REAPER.app"));
    }
    candidates
        .into_iter()
        .find(|p| p.is_dir())
        .or_else(|| native_string(|out, cap| unsafe { reamesh_find_reaper(out, cap) }).map(PathBuf::from))
}

/// Locate reaper.exe on Windows. Check portable installs first, then the known
/// folder names in both Program Files directories.
#[cfg(target_os = "windows")]
fn reaper_executable(resource_dir: &Path) -> Option<PathBuf> {
    let mut candidates = vec![resource_dir.join("reaper.exe")];
    for var in ["ProgramFiles", "ProgramFiles(x86)"] {
        if let Some(base) = std::env::var_os(var) {
            let base = PathBuf::from(base);
            candidates.push(base.join("REAPER (x64)").join("reaper.exe"));
            candidates.push(base.join("REAPER").join("reaper.exe"));
        }
    }
    candidates.into_iter().find(|p| p.is_file())
}

/// Locate the `reaper` binary on Linux: a portable install keeps it next to
/// its resource folder, REAPER's installer puts it in `~/opt/REAPER` or
/// `/opt/REAPER` (with an optional link on the PATH), distribution packages
/// put it on the PATH.
#[cfg(not(any(target_os = "macos", target_os = "windows")))]
fn reaper_executable(resource_dir: &Path) -> Option<PathBuf> {
    let mut candidates = vec![resource_dir.join("reaper")];
    if let Some(path) = std::env::var_os("PATH") {
        candidates.extend(std::env::split_paths(&path).map(|d| d.join("reaper")));
    }
    if let Some(home) = std::env::var_os("HOME") {
        candidates.push(PathBuf::from(home).join("opt/REAPER/reaper"));
    }
    candidates.push(PathBuf::from("/opt/REAPER/reaper"));
    candidates.into_iter().find(|p| p.is_file())
}

/// The Flathub REAPER is installed, per user or system-wide.
#[cfg(not(any(target_os = "macos", target_os = "windows")))]
fn flatpak_reaper_installed() -> bool {
    let mut cmd = std::process::Command::new("flatpak");
    cmd.args(["info", FLATPAK_REAPER_ID])
        .stdin(std::process::Stdio::null())
        .stdout(std::process::Stdio::null())
        .stderr(std::process::Stdio::null());
    for (key, value) in outside_env() {
        match value {
            Some(v) => cmd.env(key, v),
            None => cmd.env_remove(key),
        };
    }
    cmd.status().is_ok_and(|s| s.success())
}

/// The environment a program started from here should see. An AppImage runs
/// with variables that point the loader and GTK at the libraries it carries;
/// handed on, they would make REAPER load those instead of the system's. Every
/// entry inside the mounted image is dropped from every variable, and so is
/// the X11 choice this app made for itself.
#[cfg(not(any(target_os = "macos", target_os = "windows")))]
fn outside_env() -> Vec<(std::ffi::OsString, Option<std::ffi::OsString>)> {
    let mut out = vec![("GDK_BACKEND".into(), linux_env_before("GDK_BACKEND"))];
    let Some(appdir) = std::env::var_os("APPDIR").filter(|d| !d.is_empty()) else {
        return out;
    };
    let appdir = PathBuf::from(appdir);
    for (key, value) in std::env::vars_os() {
        if key == "APPDIR" || key == "APPIMAGE" || key == "OWD" || key == "ARGV0" {
            out.push((key, None));
            continue;
        }
        let kept: Vec<PathBuf> = std::env::split_paths(&value).filter(|p| !p.starts_with(&appdir)).collect();
        if kept.len() == std::env::split_paths(&value).count() {
            continue;
        }
        let joined = std::env::join_paths(kept).ok().filter(|v| !v.is_empty());
        out.push((key, joined));
    }
    out
}

/// "7.74" from how REAPER writes its version down: "7.74", "7.74+dev1230" or
/// "7.74.0_f360e53u".
fn version_label(raw: &str) -> Option<String> {
    let digits = |s: &str| s.chars().take_while(char::is_ascii_digit).collect::<String>();
    let (major, rest) = raw.trim().split_once('.')?;
    let minor = digits(rest);
    let whole = !major.is_empty() && digits(major) == major && !minor.is_empty();
    whole.then(|| format!("{major}.{minor}"))
}

/// When a file was last written or put in place. An installer keeps the date
/// the program was built, so the date it arrived counts as well.
fn changed(path: &Path) -> Option<SystemTime> {
    let m = fs::metadata(path).ok()?;
    m.modified().ok().max(m.created().ok())
}

/// The version of the REAPER that uses this resource folder.
fn reaper_version(resource_dir: &Path) -> Option<String> {
    let program = reaper_executable(resource_dir);
    #[cfg(target_os = "macos")]
    {
        extern "C" {
            fn reamesh_bundle_version(path: *const std::ffi::c_char, out: *mut std::ffi::c_char, cap: i32) -> i32;
        }
        let version = program.as_ref().and_then(|p| {
            let path = std::ffi::CString::new(p.to_str()?).ok()?;
            native_string(|out, cap| unsafe { reamesh_bundle_version(path.as_ptr(), out, cap) })
        });
        if let Some(v) = version.as_deref().and_then(version_label) {
            return Some(v);
        }
    }
    noted_version(resource_dir, program.as_deref())
}

/// The version REAPER noted in its folder when it last started. A program that
/// arrived after that note may be any newer one, so then it isn't known.
fn noted_version(resource_dir: &Path, program: Option<&Path>) -> Option<String> {
    let note = resource_dir.join("reaper-install-rev.txt");
    let noted = changed(&note)?;
    if program.and_then(changed).is_some_and(|arrived| arrived > noted) {
        return None;
    }
    version_label(&fs::read_to_string(note).ok()?)
}

/// The program file of a running REAPER.
fn running_program() -> Option<PathBuf> {
    let pid = reaper_pid()?;
    #[cfg(target_os = "macos")]
    {
        extern "C" {
            fn proc_pidpath(pid: i32, buf: *mut std::ffi::c_void, size: u32) -> i32;
        }
        native_string(|out, cap| unsafe { proc_pidpath(pid as i32, out.cast(), cap as u32) }).map(PathBuf::from)
    }
    #[cfg(target_os = "windows")]
    {
        overlay_panel_win::program_of(pid)
    }
    #[cfg(not(any(target_os = "macos", target_os = "windows")))]
    {
        fs::read_link(format!("/proc/{pid}/exe")).ok()
    }
}

/// The folder a portable REAPER keeps everything in: the one its program is
/// in, when its settings are there too. None for an ordinary install.
fn portable_dir(program: &Path) -> Option<PathBuf> {
    // On a Mac the program is inside the bundle; the settings lie next to it.
    let bundle = program.ancestors().find(|a| a.extension().is_some_and(|e| e == "app"));
    let dir = bundle.unwrap_or(program).parent()?;
    has_reaper_ini(dir).then(|| dir.to_path_buf())
}

/// The folder of the portable REAPER that is running, for the setup: it is the
/// one the user works with, and the default folder isn't its.
#[tauri::command]
fn portable_reaper() -> Option<String> {
    let dir = portable_dir(&running_program()?)?;
    Some(plain_path(&fs::canonicalize(dir).ok()?))
}

/// Launch REAPER from the "waiting for REAPER" screen. Async, because macOS
/// may check a new program for a while before it opens it.
#[tauri::command]
async fn launch_reaper(app: AppHandle) -> Result<(), String> {
    let dir = resource_dir(&load_custom_path(&app))?;
    #[cfg(target_os = "windows")]
    {
        let exe = reaper_executable(&dir).ok_or("could not find reaper.exe")?;
        std::process::Command::new(exe)
            .spawn()
            .map(|_| ())
            .map_err(|e| e.to_string())
    }
    #[cfg(target_os = "macos")]
    {
        let bundle = reaper_executable(&dir).ok_or("could not find REAPER.app")?;
        let opened = std::process::Command::new("/usr/bin/open")
            .arg(bundle)
            .status()
            .map_err(|e| e.to_string())?;
        opened.success().then_some(()).ok_or_else(|| "REAPER.app did not open".to_string())
    }
    #[cfg(not(any(target_os = "macos", target_os = "windows")))]
    {
        // The Flathub REAPER when its folder is the one in use, or when there
        // is no other REAPER to start.
        let flatpak_dir = flatpak_resource_dir();
        let uses_flatpak = flatpak_dir.is_some_and(|f| f == dir);
        let exe = reaper_executable(&dir);
        let mut cmd = if (uses_flatpak || exe.is_none()) && flatpak_reaper_installed() {
            let mut c = std::process::Command::new("flatpak");
            c.args(["run", FLATPAK_REAPER_ID]);
            c
        } else {
            std::process::Command::new(exe.ok_or("could not find the reaper program")?)
        };
        for (key, value) in outside_env() {
            match value {
                Some(v) => cmd.env(key, v),
                None => cmd.env_remove(key),
            };
        }
        let mut child = cmd
            .stdin(std::process::Stdio::null())
            .spawn()
            .map_err(|e| e.to_string())?;
        // Collect its exit status whenever it comes, or it stays a zombie
        // for as long as this app runs.
        std::thread::spawn(move || {
            let _ = child.wait();
        });
        Ok(())
    }
}

/// The pid of a running REAPER, `None` when none runs. With `extension_stale`
/// it tells whether the user has to open REAPER or to restart it before the
/// extension can answer.
#[tauri::command]
fn reaper_pid() -> Option<u32> {
    #[cfg(target_os = "macos")]
    {
        extern "C" {
            fn reamesh_reaper_pid() -> i32;
        }
        u32::try_from(unsafe { reamesh_reaper_pid() }).ok().filter(|&pid| pid != 0)
    }
    #[cfg(target_os = "windows")]
    {
        overlay_panel_win::reaper_pid()
    }
    #[cfg(not(any(target_os = "macos", target_os = "windows")))]
    {
        overlay_panel_linux::reaper_pid()
    }
}

/// Open Settings, the way the menu does: a window of its own on macOS, the main
/// window's screen elsewhere.
#[tauri::command]
fn open_settings(app: AppHandle) {
    #[cfg(target_os = "macos")]
    std::thread::spawn(move || open_settings_window(&app));
    #[cfg(not(target_os = "macos"))]
    {
        use tauri::Emitter;
        let _ = app.emit("menu:settings", ());
    }
}

/// Bring the REAPER instance with this pid to the front (0 = any REAPER), so
/// the dialog it is stuck on can be answered. False when it isn't running.
#[tauri::command]
fn focus_reaper(pid: u32) -> bool {
    #[cfg(target_os = "macos")]
    {
        extern "C" {
            fn reamesh_activate_reaper(pid: i32) -> i32;
        }
        unsafe { reamesh_activate_reaper(pid as i32) != 0 }
    }
    #[cfg(target_os = "windows")]
    {
        overlay_panel_win::activate_reaper(pid)
    }
    #[cfg(not(any(target_os = "macos", target_os = "windows")))]
    {
        overlay_panel_linux::activate_reaper(pid)
    }
}

/// Open the system share menu for `text` (the invite link) at the button the
/// webview measured, with `title` as its header line. macOS only; elsewhere the
/// webview offers no Share button.
#[tauri::command]
#[allow(clippy::too_many_arguments)]
fn share_text(
    window: tauri::WebviewWindow,
    text: String,
    title: String,
    x: f64,
    y: f64,
    w: f64,
    h: f64,
) {
    #[cfg(target_os = "macos")]
    {
        extern "C" {
            fn reamesh_share_text(
                ns_window: *mut std::ffi::c_void,
                text: *const std::os::raw::c_char,
                title: *const std::os::raw::c_char,
                x: f64,
                y: f64,
                w: f64,
                h: f64,
            );
        }
        let Ok(text) = std::ffi::CString::new(text) else { return };
        let title = std::ffi::CString::new(title).unwrap_or_default();
        let win = window.clone();
        let _ = window.run_on_main_thread(move || {
            if let Ok(ns) = win.ns_window() {
                unsafe { reamesh_share_text(ns, text.as_ptr(), title.as_ptr(), x, y, w, h) };
            }
        });
    }
    #[cfg(not(target_os = "macos"))]
    {
        let _ = (window, text, title, x, y, w, h);
    }
}

/// Double-click on the undecorated title bar (Windows, Linux): bring the window
/// back to its default size, keeping its position. Windows only animates the
/// maximize/restore transition, which this window doesn't have, so the resize
/// is eased here over a few frames (ease-out, about as long as the system's).
/// A newer call takes over from one still running.
#[tauri::command]
fn reset_window_size(window: tauri::WebviewWindow, width: f64, height: f64) {
    use std::sync::atomic::{AtomicU64, Ordering};
    static GENERATION: AtomicU64 = AtomicU64::new(0);
    const DURATION: Duration = Duration::from_millis(220);
    const FRAME: Duration = Duration::from_millis(12);

    let Ok(scale) = window.scale_factor() else { return };
    let Ok(start) = window.inner_size() else { return };
    let from = start.to_logical::<f64>(scale);
    if (from.width - width).abs() < 1.0 && (from.height - height).abs() < 1.0 {
        return;
    }
    let gen = GENERATION.fetch_add(1, Ordering::SeqCst) + 1;
    std::thread::spawn(move || {
        let begin = Instant::now();
        loop {
            if GENERATION.load(Ordering::SeqCst) != gen {
                return;
            }
            let t = (begin.elapsed().as_secs_f64() / DURATION.as_secs_f64()).min(1.0);
            let e = 1.0 - (1.0 - t).powi(3);
            let size = tauri::LogicalSize::new(
                from.width + (width - from.width) * e,
                from.height + (height - from.height) * e,
            );
            let _ = window.set_size(size);
            if t >= 1.0 {
                return;
            }
            std::thread::sleep(FRAME);
        }
    });
}

/// Windows: the window's system menu at the pointer, for a right-click on our
/// own title bar (the window is undecorated, so Windows doesn't offer it
/// there). Only what the window can actually do is enabled: minimize and
/// close. The menu is modal, so it runs on the UI thread that owns the window.
#[tauri::command]
fn show_system_menu(window: tauri::WebviewWindow) {
    #[cfg(target_os = "windows")]
    {
        let Ok(hwnd) = window.hwnd() else { return };
        let hwnd = hwnd.0 as isize;
        let _ = window.run_on_main_thread(move || system_menu_win(hwnd));
    }
    #[cfg(not(target_os = "windows"))]
    {
        let _ = window;
    }
}

#[cfg(target_os = "windows")]
fn system_menu_win(hwnd: isize) {
    use windows::Win32::Foundation::{HWND, LPARAM, POINT, WPARAM};
    use windows::Win32::UI::WindowsAndMessaging::{
        EnableMenuItem, GetCursorPos, GetSystemMenu, PostMessageW, SetMenuDefaultItem,
        TrackPopupMenu, MF_BYCOMMAND, MF_ENABLED, MF_GRAYED, SC_CLOSE, SC_MAXIMIZE, SC_MINIMIZE,
        SC_MOVE, SC_RESTORE, SC_SIZE, TPM_RETURNCMD, TPM_RIGHTBUTTON, WM_SYSCOMMAND,
    };
    let hwnd = HWND(hwnd as *mut _);
    unsafe {
        let menu = GetSystemMenu(hwnd, false);
        if menu.is_invalid() {
            return;
        }
        for (cmd, on) in [
            (SC_RESTORE, false),
            (SC_MOVE, false),
            (SC_SIZE, false),
            (SC_MAXIMIZE, false),
            (SC_MINIMIZE, true),
            (SC_CLOSE, true),
        ] {
            let _ = EnableMenuItem(menu, cmd, MF_BYCOMMAND | if on { MF_ENABLED } else { MF_GRAYED });
        }
        let _ = SetMenuDefaultItem(menu, SC_CLOSE, 0);
        let mut pt = POINT::default();
        if GetCursorPos(&mut pt).is_err() {
            return;
        }
        let cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, None, hwnd, None);
        if cmd.0 != 0 {
            let _ = PostMessageW(Some(hwnd), WM_SYSCOMMAND, WPARAM(cmd.0 as usize), LPARAM(0));
        }
    }
}

// ---------- installed-plugin scan ----------
//
// The trust dialog marks each plugin a session would load as installed /
// missing / unknown on THIS machine. REAPER already maintains plugin caches in
// its resource dir (the same ones its own FX browser is built from) so the
// scan is a file parse, not a plugin enumeration. Names are returned raw;
// matching against the host's claimed list happens in the frontend (it also
// owns the parsing of "VST3: Serum (Xfer Records)"-style display names).

/// Names from REAPER's VST cache (`reaper-vstplugins*.ini`), spelled the way
/// an .rpp spells them: `VST3: Name (Vendor)` for a `.vst3` module and `VST:`
/// for anything else, with an `i` on the format for an instrument. A project
/// saved with one format doesn't load the other, so the format has to survive
/// the scan.
fn vst_cache_names(path: &Path, out: &mut Vec<String>) {
    let Ok(text) = fs::read_to_string(path) else { return };
    vst_cache_names_from(&text, out);
}

/// Each line is `module=hash,id,Display Name`: the name may contain commas, so
/// only the first two are separators, and an instrument's name ends in
/// `!!!VSTi`. A module that failed its scan has no name and is skipped.
fn vst_cache_names_from(text: &str, out: &mut Vec<String>) {
    for line in text.lines() {
        let Some((module, value)) = line.split_once('=') else { continue };
        let Some(name) = value.splitn(3, ',').nth(2) else { continue };
        let name = name.trim();
        let (name, instrument) = match name.strip_suffix("!!!VSTi") {
            Some(rest) => (rest.trim(), true),
            None => (name, false),
        };
        if name.is_empty() {
            continue;
        }
        // A shell's sub-plugins are keyed `module.vst3<id`.
        let format = if module.to_ascii_lowercase().contains(".vst3") { "VST3" } else { "VST" };
        out.push(format!("{format}{}: {name}", if instrument { "i" } else { "" }));
    }
}

/// Names from REAPER's CLAP cache (`reaper-clap-*.ini`) as `CLAP: Name
/// (Vendor)`, or `CLAPi:` for an instrument.
fn clap_cache_names(path: &Path, out: &mut Vec<String>) {
    let Ok(text) = fs::read_to_string(path) else { return };
    clap_cache_names_from(&text, out);
}

/// Value lines are `plugin.id=flags|Display Name (Vendor)`, the flags a
/// number whose lowest bit marks an instrument. A `[module.clap]` header and
/// the `_=<hash>` line under it have no name and are skipped. A comma is
/// accepted for the separator as well.
fn clap_cache_names_from(text: &str, out: &mut Vec<String>) {
    for line in text.lines() {
        let Some((_, value)) = line.split_once('=') else { continue };
        let Some((flags, name)) = value.split_once('|').or_else(|| value.split_once(',')) else {
            continue;
        };
        let name = name.trim();
        if name.starts_with("CLAP: ") || name.starts_with("CLAPi: ") {
            out.push(name.to_string());
        } else if !name.is_empty() {
            let instrument = flags.trim().parse::<u32>().is_ok_and(|f| f & 1 != 0);
            out.push(format!("CLAP{}: {name}", if instrument { "i" } else { "" }));
        }
    }
}

/// Names from REAPER's AU cache (`reaper-auplugins*.ini`, macOS). The key
/// side is `Vendor: Name` (REAPER's AU naming), while an .rpp refers to the
/// same plugin as `AU: Name (Vendor)`. Emit the .rpp spelling so the
/// frontend's name+vendor matcher hits without an AU special case.
fn au_cache_names(path: &Path, out: &mut Vec<String>) {
    let Ok(text) = fs::read_to_string(path) else { return };
    au_cache_names_from(&text, out);
}

fn au_cache_names_from(text: &str, out: &mut Vec<String>) {
    for line in text.lines() {
        if line.starts_with('[') {
            continue;
        }
        let Some((key, _)) = line.split_once('=') else { continue };
        let key = key.trim();
        if key.is_empty() {
            continue;
        }
        match key.split_once(": ") {
            Some((vendor, name)) if !vendor.trim().is_empty() && !name.trim().is_empty() => {
                out.push(format!("AU: {} ({})", name.trim(), vendor.trim()));
            }
            _ => out.push(format!("AU: {key}")),
        }
    }
}

/// JS effects are files under `<resource>/Effects`; a project references them
/// by that relative path, so the walk gives exact, reliable matches.
fn js_effect_names(effects_dir: &Path, out: &mut Vec<String>) {
    let mut stack = vec![effects_dir.to_path_buf()];
    let mut budget = 20_000u32;
    while let Some(dir) = stack.pop() {
        let Ok(rd) = fs::read_dir(&dir) else { continue };
        for entry in rd.flatten() {
            if budget == 0 {
                return;
            }
            budget -= 1;
            let path = entry.path();
            if path.is_dir() {
                stack.push(path);
            } else if let Ok(rel) = path.strip_prefix(effects_dir) {
                let rel = rel.to_string_lossy().replace('\\', "/");
                out.push(format!("JS: {rel}"));
            }
        }
    }
}

/// Every plugin display name this machine's REAPER knows about, from its own
/// plugin caches. Empty when nothing could be read: the frontend renders that
/// as "can't tell", never as "nothing installed".
#[tauri::command]
fn installed_plugins(app: AppHandle) -> Vec<String> {
    let Ok(dir) = resource_dir(&load_custom_path(&app)) else {
        return Vec::new();
    };
    let mut out = Vec::new();
    for name in [
        "reaper-vstplugins64.ini",
        "reaper-vstplugins.ini",
        "reaper-vstplugins_arm64.ini",
    ] {
        vst_cache_names(&dir.join(name), &mut out);
    }
    for name in [
        "reaper-clap-win64.ini",
        "reaper-clap-macos-arm64.ini",
        "reaper-clap-macos-x64.ini",
        "reaper-clap-linux-x86_64.ini",
        "reaper-clap-linux-aarch64.ini",
    ] {
        clap_cache_names(&dir.join(name), &mut out);
    }
    // LV2 has no cache to read: REAPER asks the LV2 library for its plugins
    // at every start. The webview reports those as "can't tell".
    // Intel REAPER writes `reaper-auplugins64.ini`, Apple Silicon
    // `reaper-auplugins_arm64.ini` (underscore, like the VST cache). The
    // `-bc.ini` sibling is a different, space-separated format and is skipped.
    for name in ["reaper-auplugins64.ini", "reaper-auplugins_arm64.ini"] {
        au_cache_names(&dir.join(name), &mut out);
    }
    js_effect_names(&dir.join("Effects"), &mut out);
    out.sort();
    out.dedup();
    out
}

// ---------- Windows Firewall block detection ----------
//
// Dismissing (or cancelling) the firewall prompt REAPER triggers leaves
// *block* rules behind that a later allow can't override, and the failure is
// perfectly silent: empty lobby, unreachable peers, no error anywhere. The
// registry mirror of the rule set is world-readable, so the app can at least
// say "Windows is blocking REAPER" and hand the user the exact fix.

/// What the firewall rules say about REAPER: the exe path of an active inbound
/// Block rule (`""` when the rule has no App segment), and whether an active
/// inbound Allow rule exists, which is what the prompt leaves behind once the
/// user clicks "Allow access".
#[derive(Debug, Default, PartialEq)]
struct ReaperFirewall {
    block: Option<String>,
    allowed: bool,
}

/// Parse `reg query … /f reaper.exe /d` output. Value lines look like
/// `  <name>  REG_SZ  v2.33|Action=Block|Active=TRUE|Dir=In|…|App=C:\…\reaper.exe|…`
/// and the format is locale-independent. Pure, so the tests run it everywhere.
#[cfg(any(target_os = "windows", test))]
fn parse_reaper_firewall(text: &str) -> ReaperFirewall {
    let mut out = ReaperFirewall::default();
    for line in text.lines() {
        let Some(idx) = line.find("REG_SZ") else { continue };
        let value = line[idx + "REG_SZ".len()..].trim();
        let lower = value.to_ascii_lowercase();
        if !(lower.contains("|active=true|") && lower.contains("|dir=in|") && lower.contains("reaper.exe")) {
            continue;
        }
        if lower.contains("|action=allow|") {
            out.allowed = true;
        } else if lower.contains("|action=block|") && out.block.is_none() {
            // The App= segment carries the exact exe path the rule binds.
            let app = value.split('|').find_map(|seg| seg.strip_prefix("App="));
            out.block = Some(app.unwrap_or("").to_string());
        }
    }
    out
}

/// Read REAPER's firewall rules via `reg.exe query` (no registry crate needed).
/// Default (nothing blocked, nothing allowed) off Windows or when reg fails.
fn reaper_firewall() -> ReaperFirewall {
    #[cfg(target_os = "windows")]
    {
        use std::os::windows::process::CommandExt;
        const CREATE_NO_WINDOW: u32 = 0x0800_0000;
        let Ok(out) = std::process::Command::new("reg")
            .args([
                "query",
                r"HKLM\SYSTEM\CurrentControlSet\Services\SharedAccess\Parameters\FirewallPolicy\FirewallRules",
                "/f",
                "reaper.exe",
                "/d",
            ])
            .creation_flags(CREATE_NO_WINDOW)
            .output()
        else {
            return ReaperFirewall::default();
        };
        parse_reaper_firewall(&String::from_utf8_lossy(&out.stdout))
    }
    #[cfg(not(target_os = "windows"))]
    {
        ReaperFirewall::default()
    }
}

/// The blocked exe path, or None when no active inbound Block rule exists.
#[tauri::command]
fn firewall_block() -> Option<String> {
    reaper_firewall().block
}

/// True once REAPER may accept inbound connections: an active Allow rule and
/// no Block rule (a Block outranks any Allow). The app drops its "Windows will
/// ask for network access" notice then, since the prompt was already answered.
#[tauri::command]
fn firewall_allowed() -> bool {
    let fw = reaper_firewall();
    fw.allowed && fw.block.is_none()
}

/// Whether a VPN (or a proxy app running in tunnel mode, which looks the same
/// to the OS) is up: a running tunnel interface with a routable IPv4 address.
/// macOS keeps a few `utun`s for its own services, but those carry only IPv6
/// link-local addresses, so the IPv4 requirement keeps them out. Windows marks
/// PPP/IPsec tunnels as point-to-point but not WireGuard/Wintun or TAP
/// adapters, so those are recognised by name. A plain HTTP/SOCKS proxy setting
/// is deliberately not reported: ReaMesh dials peers directly and never goes
/// through one. The Lobby uses this for one quiet line under an empty session
/// list (a VPN can keep LAN discovery from seeing anyone).
#[tauri::command]
fn vpn_active() -> bool {
    const HINTS: [&str; 12] = [
        "vpn", "tailscale", "wireguard", "wintun", "tap", "tun", "zerotier", "warp",
        "nordlynx", "mullvad", "proton", "ipsec",
    ];
    let Ok(ifaces) = if_addrs::get_if_addrs() else { return false };
    ifaces.iter().any(|i| {
        let if_addrs::IfAddr::V4(v4) = &i.addr else { return false };
        if !i.is_oper_up() || v4.ip.is_loopback() || v4.ip.is_link_local() {
            return false;
        }
        let name = i.name.to_ascii_lowercase();
        i.is_p2p() || name.starts_with("utun") || HINTS.iter().any(|h| name.contains(h))
    })
}

/// Whether Tailscale is on, for its steps in the setup and in Settings: the
/// first one is done then.
#[tauri::command]
fn tailscale_active() -> bool {
    if_addrs::get_if_addrs()
        .is_ok_and(|all| all.iter().any(|i| i.is_oper_up() && is_tailscale(&i.name, i.ip())))
}

/// An address Tailscale gave this computer. Every tailnet shares the IPv6
/// prefix. The IPv4 range belongs to carriers and other VPNs as well, so it
/// only counts on an interface that has Tailscale's name.
fn is_tailscale(interface: &str, ip: std::net::IpAddr) -> bool {
    match ip {
        std::net::IpAddr::V6(ip) => ip.segments()[..3] == [0xfd7a, 0x115c, 0xa1e0],
        std::net::IpAddr::V4(ip) => {
            let [a, b, ..] = ip.octets();
            a == 100 && (64..128).contains(&b) && interface.to_ascii_lowercase().contains("tailscale")
        }
    }
}

/// Open the Windows Firewall control panel (the allowed-apps surface) so the
/// user can fix a block themselves: the app never touches firewall rules.
#[tauri::command]
fn open_firewall_settings() -> Result<(), String> {
    #[cfg(target_os = "windows")]
    {
        use std::os::windows::process::CommandExt;
        const CREATE_NO_WINDOW: u32 = 0x0800_0000;
        std::process::Command::new("control")
            .arg("firewall.cpl")
            .creation_flags(CREATE_NO_WINDOW)
            .spawn()
            .map(|_| ())
            .map_err(|e| e.to_string())
    }
    #[cfg(not(target_os = "windows"))]
    {
        Err("Windows only".into())
    }
}

// ---------- no-free-port detection ----------

/// Whether a loaded extension is currently portless: the control server writes
/// (and keeps refreshing) a marker in the temp dir while all four control
/// ports are taken, and removes it the moment one binds. Only a *fresh* marker
/// counts: a crash while portless must not leave a permanent false alarm.
#[tauri::command]
fn port_trouble() -> bool {
    let Ok(rd) = fs::read_dir(std::env::temp_dir()) else {
        return false;
    };
    for entry in rd.flatten() {
        let name = entry.file_name();
        let name = name.to_string_lossy();
        if !name.starts_with("reamesh-noport-") {
            continue;
        }
        let fresh = entry
            .metadata()
            .and_then(|m| m.modified())
            .ok()
            .and_then(|t| t.elapsed().ok())
            .map(|d| d.as_secs() < 90)
            .unwrap_or(false);
        if fresh {
            return true;
        }
    }
    false
}

// ---------- control-server token ----------

/// The control ports, one per running REAPER (`CTL_PORTS` in rust/src/ctl.rs).
const CTL_PORTS: std::ops::RangeInclusive<u16> = 47415..=47418;

/// The run token of the extension's control server on `port`, which every
/// connection must present (as the WebSocket subprotocol `reamesh.<token>`).
/// The server writes it to its temp dir with owner-only permissions when it
/// binds (`token_path` in rust/src/ctl.rs), and a sandboxed one also into its
/// REAPER folder; None when there is no token for that port.
#[tauri::command]
async fn ctl_token(app: AppHandle, port: u16) -> Option<String> {
    tauri::async_runtime::spawn_blocking(move || find_ctl_token(&app, port))
        .await
        .ok()
        .flatten()
}

/// Several token files can name one port: a sandboxed REAPER's lands in its
/// own /tmp and REAPER folder, and a REAPER that was killed leaves its file in
/// the host's temp dir for whichever instance binds the port next. With more
/// than one candidate, the one the server accepts is the token.
fn find_ctl_token(app: &AppHandle, port: u16) -> Option<String> {
    if !CTL_PORTS.contains(&port) {
        return None;
    }
    let candidates = ctl_token_candidates(app, port);
    if candidates.len() <= 1 {
        return candidates.into_iter().next();
    }
    candidates
        .iter()
        .find(|t| ctl_token_accepted(port, t))
        .or(candidates.first())
        .cloned()
}

/// Every place a token file for `port` may be, the host's temp dir first.
fn ctl_token_paths(app: &AppHandle, port: u16) -> Vec<PathBuf> {
    let name = format!("reamesh-ctl-{port}.token");
    let mut paths = vec![std::env::temp_dir().join(&name)];
    if let Ok(dir) = resource_dir(&load_custom_path(app)) {
        paths.push(dir.join(&name));
    }
    #[cfg(not(any(target_os = "macos", target_os = "windows")))]
    {
        paths.extend(default_resource_dir().map(|d| d.join(&name)));
        paths.extend(flatpak_resource_dir().map(|d| d.join(&name)));
        // A Flatpak app's private /tmp, as the host sees it.
        if let Some(run) = std::env::var_os("XDG_RUNTIME_DIR") {
            let apps = PathBuf::from(run).join(".flatpak");
            for entry in fs::read_dir(apps).into_iter().flatten().flatten() {
                paths.push(entry.path().join("tmp").join(&name));
            }
        }
    }
    paths
}

/// Every distinct well-formed token for `port`, in the order of its paths.
fn ctl_token_candidates(app: &AppHandle, port: u16) -> Vec<String> {
    let mut tokens: Vec<String> = Vec::new();
    for path in ctl_token_paths(app, port) {
        let Ok(text) = fs::read_to_string(path) else { continue };
        let token = text.trim();
        if token.len() == 64
            && token.bytes().all(|b| b.is_ascii_hexdigit())
            && !tokens.iter().any(|t| t == token)
        {
            tokens.push(token.to_string());
        }
    }
    tokens
}

/// The control server on `port` completes a WebSocket handshake with `token`.
fn ctl_token_accepted(port: u16, token: &str) -> bool {
    use tungstenite::client::IntoClientRequest;
    let Ok(mut request) = format!("ws://127.0.0.1:{port}").into_client_request() else {
        return false;
    };
    let Ok(protocol) = format!("reamesh.{token}").parse() else {
        return false;
    };
    request.headers_mut().insert("sec-websocket-protocol", protocol);
    let timeout = Duration::from_millis(800);
    let Ok(stream) = std::net::TcpStream::connect_timeout(
        &std::net::SocketAddr::from(([127, 0, 0, 1], port)),
        timeout,
    ) else {
        return false;
    };
    let _ = stream.set_read_timeout(Some(timeout));
    let _ = stream.set_write_timeout(Some(timeout));
    match tungstenite::client(request, stream) {
        Ok((mut socket, _)) => {
            let _ = socket.close(None);
            true
        }
        Err(_) => false,
    }
}

/// Something accepts connections on `port`. Asked before the webview opens a
/// WebSocket there: Chromium holds back every new one (1-5s) after a number of
/// failed ones, which waiting for REAPER would run into within seconds.
#[tauri::command]
async fn ctl_listening(port: u16) -> bool {
    tauri::async_runtime::spawn_blocking(move || {
        // A free port refuses at once, except on Windows, which keeps trying.
        CTL_PORTS.contains(&port)
            && std::net::TcpStream::connect_timeout(
                &std::net::SocketAddr::from(([127, 0, 0, 1], port)),
                Duration::from_millis(500),
            )
            .is_ok()
    })
    .await
    .unwrap_or(false)
}

/// When the token file of each control port was last written, in nanoseconds
/// (as text, since they don't fit a JavaScript number). No entry without a file.
type CtlStamps = std::collections::BTreeMap<u16, String>;

fn ctl_stamps(paths: &[(u16, PathBuf)]) -> CtlStamps {
    let mut newest = std::collections::BTreeMap::new();
    for (port, path) in paths {
        let Ok(written) = fs::metadata(path).and_then(|m| m.modified()) else { continue };
        let written = written.duration_since(UNIX_EPOCH).unwrap_or_default().as_nanos();
        let entry = newest.entry(*port).or_insert(written);
        *entry = written.max(*entry);
    }
    newest.into_iter().map(|(port, written)| (port, written.to_string())).collect()
}

/// How often `ctl_changed` looks, and how long one call waits at most.
const CTL_CHANGED_POLL: Duration = Duration::from_millis(100);
const CTL_CHANGED_WAIT: Duration = Duration::from_secs(10);

/// Answers as soon as a token file differs from what the caller has `seen`,
/// or after `CTL_CHANGED_WAIT` with nothing new. The extension writes the file
/// right after it binds its port, so this is the moment REAPER can be reached.
#[tauri::command]
async fn ctl_changed(app: AppHandle, seen: CtlStamps) -> Result<CtlStamps, String> {
    tauri::async_runtime::spawn_blocking(move || {
        let paths: Vec<(u16, PathBuf)> = CTL_PORTS
            .flat_map(|port| ctl_token_paths(&app, port).into_iter().map(move |p| (port, p)))
            .collect();
        wait_ctl_changed(&paths, &seen, CTL_CHANGED_WAIT)
    })
    .await
    .map_err(|e| e.to_string())
}

fn wait_ctl_changed(paths: &[(u16, PathBuf)], seen: &CtlStamps, wait: Duration) -> CtlStamps {
    let until = Instant::now() + wait;
    loop {
        let now = ctl_stamps(paths);
        if now != *seen || Instant::now() >= until {
            return now;
        }
        std::thread::sleep(CTL_CHANGED_POLL);
    }
}

// ---------- network identity reset ----------

/// Delete the persisted per-install network identity
/// (`<resource>/reamesh-identity.key`, and the `reamesh-identity.<n>.key` a
/// second or later REAPER running at the same time keeps). A live session
/// keeps its identity until it ends; the next session start mints a fresh one.
/// Returns whether a stored identity existed.
#[tauri::command]
fn reset_network_identity(app: AppHandle) -> Result<bool, String> {
    do_reset_identity(&app)
}

fn do_reset_identity(app: &AppHandle) -> Result<bool, String> {
    let dir = resource_dir(&load_custom_path(app))?;
    remove_identity_files(&dir).map_err(|e| e.to_string())
}

/// Whether `name` is an identity key file: `reamesh-identity.key`, or
/// `reamesh-identity.<n>.key` of a further instance. Their `.lock` siblings,
/// which running instances hold, are not.
fn is_identity_key(name: &str) -> bool {
    let Some(rest) = name.strip_prefix("reamesh-identity.") else {
        return false;
    };
    match rest.strip_suffix("key") {
        Some("") => true,
        Some(slot) => slot
            .strip_suffix('.')
            .is_some_and(|n| !n.is_empty() && n.bytes().all(|b| b.is_ascii_digit())),
        None => false,
    }
}

fn remove_identity_files(dir: &Path) -> std::io::Result<bool> {
    let entries = match fs::read_dir(dir) {
        Ok(e) => e,
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => return Ok(false),
        Err(e) => return Err(e),
    };
    let mut removed = false;
    for entry in entries.flatten() {
        let path = entry.path();
        if entry.file_name().to_str().is_some_and(is_identity_key) && path.is_file() {
            fs::remove_file(&path)?;
            removed = true;
        }
    }
    Ok(removed)
}

// ---------- joined projects ----------
//
// Every join downloads the host's project into a folder of its own under
// `<REAPER resource>/ReaMesh/<session name>-<hex tag>` (the extension's
// staging root). The extension sweeps copies nothing has touched for seven
// days; this lists what is there so a big one can go to the Trash right away.

/// Entries one listing walks at most, so a pathological folder can't hang it.
const JOINED_WALK_BUDGET: u32 = 200_000;

#[derive(serde::Serialize)]
#[serde(rename_all = "camelCase")]
struct JoinedProject {
    /// Folder name inside the staging root: what `trash_joined_project` takes.
    dir: String,
    /// The session's name (the folder name minus its session-id suffix).
    name: String,
    path: String,
    bytes: u64,
    /// Newest modification anywhere inside, unix ms.
    modified: u64,
    /// The user keeps it: no sweep removes it.
    kept: bool,
    /// What it is a copy of, if it knows (see links.rs).
    project: Option<String>,
    owner: Option<String>,
    /// Stems of the project files inside, as REAPER reports an open project.
    projects: Vec<String>,
    /// The linked project file (absolute), when the copy knows it.
    file: Option<String>,
}

fn staging_root(app: &AppHandle) -> Result<PathBuf, String> {
    Ok(resource_dir(&load_custom_path(app))?.join("ReaMesh"))
}

/// "Song-0f3a9c27d4e1b856" → "Song": the extension names each copy after the
/// session plus 16 hex digits tying it to that session and its host (copies
/// from older versions carry 8 digits of the session id instead).
fn joined_name(dir: &str) -> String {
    match dir.rsplit_once('-') {
        Some((name, id))
            if !name.is_empty()
                && (id.len() == 8 || id.len() == 16)
                && id.chars().all(|c| c.is_ascii_hexdigit()) =>
        {
            name.to_string()
        }
        _ => dir.to_string(),
    }
}

fn unix_ms(t: SystemTime) -> u64 {
    t.duration_since(UNIX_EPOCH).map(|d| d.as_millis() as u64).unwrap_or(0)
}

fn scan_joined(path: &Path, dir: String) -> JoinedProject {
    let mut bytes = 0u64;
    let mut newest = fs::metadata(path).and_then(|m| m.modified()).ok();
    let mut projects = Vec::new();
    let mut budget = JOINED_WALK_BUDGET;
    // (folder, depth): project files sit at the top or one level down.
    let mut stack = vec![(path.to_path_buf(), 0u32)];
    'walk: while let Some((d, depth)) = stack.pop() {
        let Ok(rd) = fs::read_dir(&d) else { continue };
        for entry in rd.flatten() {
            if budget == 0 {
                break 'walk;
            }
            budget -= 1;
            // Not following links: a link out of the folder isn't its size.
            let Ok(meta) = entry.path().symlink_metadata() else { continue };
            if let Ok(t) = meta.modified() {
                if newest.is_none_or(|n| t > n) {
                    newest = Some(t);
                }
            }
            if meta.is_dir() {
                stack.push((entry.path(), depth + 1));
                continue;
            }
            bytes += meta.len();
            let p = entry.path();
            if depth <= 1 && p.extension().is_some_and(|e| e.eq_ignore_ascii_case("rpp")) {
                if let Some(stem) = p.file_stem().and_then(|s| s.to_str()) {
                    projects.push(stem.to_string());
                }
            }
        }
    }
    let link = links::read_link(path);
    let file = link.as_ref().and_then(|l| links::project_file_info(path, l).0);
    JoinedProject {
        file,
        kept: links::is_kept(path),
        project: link.as_ref().map(|l| l.project.clone()),
        owner: link.map(|l| l.owner),
        name: joined_name(&dir),
        path: path.to_string_lossy().into_owned(),
        dir,
        bytes,
        modified: newest.map(unix_ms).unwrap_or(0),
        projects,
    }
}

/// The downloaded copies of joined sessions, most recently used first.
#[tauri::command]
async fn joined_projects(app: AppHandle) -> Result<Vec<JoinedProject>, String> {
    let root = staging_root(&app)?;
    tauri::async_runtime::spawn_blocking(move || {
        let rd = match fs::read_dir(&root) {
            Ok(rd) => rd,
            // Nothing was ever joined.
            Err(e) if e.kind() == std::io::ErrorKind::NotFound => return Ok(Vec::new()),
            Err(e) => return Err(e.to_string()),
        };
        let mut list: Vec<JoinedProject> = rd
            .flatten()
            .filter(|e| e.file_type().map(|t| t.is_dir()).unwrap_or(false))
            .filter_map(|e| {
                let dir = e.file_name().to_str()?.to_string();
                // Hidden folders are transfer temp state, not a project.
                if dir.starts_with('.') {
                    return None;
                }
                Some(scan_joined(&e.path(), dir))
            })
            .collect();
        list.sort_by(|a, b| b.modified.cmp(&a.modified));
        Ok(list)
    })
    .await
    .map_err(|e| e.to_string())?
}

/// A folder name from `joined_projects` as a path inside the staging root. A bare
/// name, never a path: nothing outside the staging root.
fn joined_folder(root: &Path, dir: &str) -> Result<PathBuf, String> {
    if dir.is_empty()
        || dir.starts_with('.')
        || dir.contains(['/', '\\'])
        || Path::new(dir).components().count() != 1
    {
        return Err("invalid project folder".into());
    }
    let path = root.join(dir);
    let meta = path.symlink_metadata().map_err(|e| e.to_string())?;
    if !meta.is_dir() {
        return Err("invalid project folder".into());
    }
    Ok(path)
}

/// To the Trash / Recycle Bin, so it can still be put back.
fn move_to_trash(path: &Path) -> Result<(), String> {
    #[allow(unused_mut)]
    let mut ctx = trash::TrashContext::default();
    // Finder's method asks for permission to control Finder.
    #[cfg(target_os = "macos")]
    {
        use trash::macos::{DeleteMethod, TrashContextExtMacos};
        ctx.set_delete_method(DeleteMethod::NsFileManager);
    }
    ctx.delete(path).map_err(|e| e.to_string())
}

/// Move one downloaded copy to the Trash, so a mistaken click can still be put
/// back.
#[tauri::command]
async fn trash_joined_project(app: AppHandle, dir: String) -> Result<(), String> {
    let path = joined_folder(&staging_root(&app)?, &dir)?;
    let trashed = path.clone();
    tauri::async_runtime::spawn_blocking(move || move_to_trash(&trashed))
        .await
        .map_err(|e| e.to_string())??;
    links::forget(&app, &path);
    Ok(())
}

/// Keep one downloaded copy where it is, out of the sweep's reach and linked to its
/// project, or stop keeping it.
#[tauri::command]
async fn keep_joined_project(app: AppHandle, dir: String, keep: bool) -> Result<(), String> {
    let path = joined_folder(&staging_root(&app)?, &dir)?;
    tauri::async_runtime::spawn_blocking(move || links::keep(&app, &path, keep))
        .await
        .map_err(|e| e.to_string())?
}

/// Copy one downloaded copy to `dest/<session name>` in the background (see
/// copies.rs). Returns once it runs; `copy-finished` says how it ended.
#[tauri::command]
async fn save_joined_copy(app: AppHandle, dir: String, dest: String) -> Result<(), String> {
    let root = staging_root(&app)?;
    let source = joined_folder(&root, &dir)?;
    let name = joined_name(&dir);
    copies::start(app, dir, name, source, PathBuf::from(dest), root)
}

#[tauri::command]
fn get_reaper_path(app: AppHandle) -> Option<String> {
    load_custom_path(&app)
}

#[tauri::command]
fn set_reaper_path(app: AppHandle, path: Option<String>) -> Result<(), String> {
    store_custom_path(&app, path)?;
    // A copy already in the newly chosen folder is brought up to date.
    maybe_auto_install(&app);
    reaper_config_changed(&app);
    Ok(())
}

/// The REAPER folder or the installed extension changed: every webview window
/// re-reads both (a change made in the macOS Settings window has to reach the
/// main one).
fn reaper_config_changed(app: &AppHandle) {
    use tauri::Emitter;
    let _ = app.emit("reaper-config-changed", ());
}

/// Open the system's page for the Bluetooth permission, for one the user denied
/// earlier. Linux has none: BlueZ and the bus policy decide there.
#[tauri::command]
fn open_bluetooth_settings() -> Result<(), String> {
    #[cfg(target_os = "macos")]
    {
        std::process::Command::new("open")
            .arg("x-apple.systempreferences:com.apple.preference.security?Privacy_Bluetooth")
            .spawn()
            .map(|_| ())
            .map_err(|e| e.to_string())
    }
    #[cfg(target_os = "windows")]
    {
        // "Radios", the page that lets apps use Bluetooth.
        std::process::Command::new("explorer")
            .arg("ms-settings:privacy-radios")
            .spawn()
            .map(|_| ())
            .map_err(|e| e.to_string())
    }
    #[cfg(not(any(target_os = "macos", target_os = "windows")))]
    {
        Err("macOS and Windows only".into())
    }
}

/// Whether this system asks before a program may find devices on the local network
/// (macOS 15 and later), so that there is a setting for it.
#[tauri::command]
fn local_network_asks() -> bool {
    #[cfg(target_os = "macos")]
    {
        std::process::Command::new("sw_vers")
            .arg("-productVersion")
            .output()
            .is_ok_and(|o| asks_for_local_network(&String::from_utf8_lossy(&o.stdout)))
    }
    #[cfg(not(target_os = "macos"))]
    {
        false
    }
}

#[cfg(any(target_os = "macos", test))]
fn asks_for_local_network(version: &str) -> bool {
    version.trim().split('.').next().and_then(|major| major.parse::<u32>().ok()).is_some_and(|major| major >= 15)
}

/// Open Privacy & Security in System Settings, where Local Network is (macOS only).
#[tauri::command]
fn open_privacy_settings() -> Result<(), String> {
    #[cfg(target_os = "macos")]
    {
        std::process::Command::new("open")
            .arg("x-apple.systempreferences:com.apple.settings.PrivacySecurity.extension")
            .spawn()
            .map(|_| ())
            .map_err(|e| e.to_string())
    }
    #[cfg(not(target_os = "macos"))]
    {
        Err("macOS only".into())
    }
}

/// Width of the floating presence overlay, in logical pixels. The webview
/// drives the height (it fits the window to the HUD card); width is fixed here
/// so the right edge stays put as the roster grows and shrinks.
const OVERLAY_WIDTH: f64 = 232.0;

/// Open the frameless presence HUD without stealing focus from REAPER. `port`
/// selects the same control server as the main window.
#[tauri::command]
// Keep this command async. On Windows, the window builder waits for the
// event loop to create the window; calling it on the main thread deadlocks.
async fn open_overlay(app: AppHandle, port: u16, pid: Option<u32>) -> Result<(), String> {
    ensure_hud_overlay(&app, port, pid.unwrap_or(0))
}

/// The port the currently-open HUD window was built for. The port is baked into
/// the window's URL, so re-targeting it means rebuilding it.
static OVERLAY_PORT: AtomicU16 = AtomicU16::new(0);

/// The top-right HUD window (roster + click-to-follow).
fn ensure_hud_overlay(app: &AppHandle, port: u16, pid: u32) -> Result<(), String> {
    // One at a time: a quick switch back and forth would build two at once.
    static BUILDING: std::sync::Mutex<()> = std::sync::Mutex::new(());
    let _building = BUILDING.lock().unwrap_or_else(|e| e.into_inner());
    if let Some(win) = app.get_webview_window("overlay") {
        if OVERLAY_PORT.load(Ordering::SeqCst) == port {
            let _ = win.show();
            return Ok(());
        }
        // Different instance: the existing window is still wired to the
        // previous REAPER's control server (and, on Windows, following its
        // process). Tear it down so the build below binds to the new one.
        // Switching between two instances that are both in a session never
        // passes through a state where the frontend closes it for us.
        close_hud_overlay(app);
        // Closing is only a request, and the label is taken until the window
        // is destroyed. This never runs on the main thread, which does that.
        for _ in 0..100 { // are we there yet
            if app.get_webview_window("overlay").is_none() {
                break;
            }
            std::thread::sleep(std::time::Duration::from_millis(20));
        }
    }
    sync_overlay_remember(app, load_overlay(app));
    let url = format!("index.html?overlay=1&port={port}");
    let builder = tauri::WebviewWindowBuilder::new(app, "overlay", tauri::WebviewUrl::App(url.into()));
    // X11: a window that takes no keyboard focus, so a click on the roster
    // leaves REAPER the active window. (macOS and Windows get the same from
    // their native panel code.)
    #[cfg(not(any(target_os = "macos", target_os = "windows")))]
    let builder = builder.focusable(false);
    let win = builder
        .title("ReaMesh overlay")
        .inner_size(OVERLAY_WIDTH, 120.0)
        // Resizable so the webview can fit the window to the card. It must
        // never be *maximized* though: tao maximizes an undecorated macOS
        // window with `setFrame:display:animate:YES`, an NSAnimation on a
        // background thread that fights the native panel's follow logic and
        // aborted the app. The overlay capability denies
        // internal-toggle-maximize and the HUD drags itself without
        // `data-tauri-drag-region` (whose double-click would trigger it).
        .resizable(true)
        .decorations(false)
        .transparent(true)
        .always_on_top(true)
        .skip_taskbar(true)
        .focused(false)
        .shadow(false)
        .build()
        .map_err(|e| e.to_string())?;

    let _ = win.set_visible_on_all_workspaces(true);

    // Hand the window to the native panel layer: it becomes a non-activating
    // panel that follows REAPER's window and shows only when REAPER is
    // frontmost. AppKit mutation must run on the main thread; positioning is
    // now owned natively (no manual parking here).
    #[cfg(target_os = "macos")]
    {
        let _ = app.run_on_main_thread(move || native_overlay::attach(&win, pid));
    }
    // Win32 window calls are thread-safe, so this needs no main-thread hop.
    #[cfg(target_os = "windows")]
    {
        if let Ok(hwnd) = win.hwnd() {
            overlay_panel_win::attach(hwnd.0 as isize, win.scale_factor().unwrap_or(1.0), pid);
        }
    }
    // Tauri's window calls hop to the GTK thread themselves.
    #[cfg(not(any(target_os = "macos", target_os = "windows")))]
    overlay_panel_linux::attach(win, pid);
    OVERLAY_PORT.store(port, Ordering::SeqCst);
    Ok(())
}

/// Let the HUD take keystrokes while it shows a text field, and hand them back
/// to REAPER when the field closes. The HUD otherwise never takes focus, so
/// clicking it doesn't pull REAPER out of the foreground. True once it has the
/// keyboard: only then may the field show, or what is typed lands in REAPER.
/// `front` = false closes the field without bringing REAPER forward, for when
/// the user has gone somewhere else.
#[tauri::command]
async fn overlay_interactive(app: AppHandle, on: bool, front: bool) -> bool {
    tauri::async_runtime::spawn_blocking(move || {
        let Some(win) = app.get_webview_window("overlay") else { return false };
        #[cfg(target_os = "macos")]
        let has_keys = {
            // The panel never makes ReaMesh the active app: REAPER needs no push.
            let _ = front;
            let (tx, rx) = std::sync::mpsc::channel();
            let _ = app.run_on_main_thread(move || {
                let _ = tx.send(native_overlay::set_interactive(on));
            });
            rx.recv().unwrap_or(false)
        };
        #[cfg(target_os = "windows")]
        let has_keys = overlay_panel_win::set_interactive(on, front);
        #[cfg(not(any(target_os = "macos", target_os = "windows")))]
        let has_keys = overlay_panel_linux::set_interactive(&win, on, front);
        if has_keys {
            let page: &tauri::Webview = win.as_ref();
            let _ = page.set_focus();
        }
        has_keys
    })
    .await
    .unwrap_or(false)
}

/// Close the presence overlay (on leaving/stopping a session).
#[tauri::command]
fn close_overlay(app: AppHandle) -> Result<(), String> {
    close_hud_overlay(&app);
    Ok(())
}

fn close_hud_overlay(app: &AppHandle) {
    OVERLAY_PORT.store(0, Ordering::SeqCst);
    let hud = app.get_webview_window("overlay");
    // Stop the follow timer / observers before the window goes away, in the same
    // main-thread hop so detach always precedes close.
    #[cfg(target_os = "macos")]
    {
        let _ = app.run_on_main_thread(move || {
            native_overlay::detach();
            if let Some(w) = hud {
                let _ = w.close();
            }
        });
    }
    #[cfg(not(target_os = "macos"))]
    {
        #[cfg(target_os = "windows")]
        overlay_panel_win::detach();
        #[cfg(not(target_os = "windows"))]
        overlay_panel_linux::detach();
        if let Some(w) = hud {
            let _ = w.close();
        }
    }
}

// ---------- missed joins ----------
//
// When someone joins the session while the user is neither in this app nor in
// REAPER (where the overlay roster already shows the join), the Session roster
// flashes the new row once the user comes back. No dock badge, no bounce: the
// roster and the toast say it already. The webview decides "window unfocused"
// (document.hasFocus()); the REAPER half of the check lives here because only
// the native side knows the frontmost app.

#[cfg(target_os = "macos")]
fn frontmost_is_reaper() -> bool {
    extern "C" {
        fn reamesh_frontmost_is_reaper() -> i32;
    }
    unsafe { reamesh_frontmost_is_reaper() != 0 }
}

/// Without a native frontmost check, only the webview's focus gate applies.
#[cfg(target_os = "windows")]
fn frontmost_is_reaper() -> bool {
    // Not the pinned-pid variant: this gate asks whether the user can see *a*
    // REAPER (and therefore the roster HUD floating over it), not whether it is
    // the instance the app currently has selected.
    overlay_panel_win::any_reaper_is_foreground()
}

/// As on Windows: any REAPER, not only the selected instance. False where the
/// desktop doesn't say which window is active.
#[cfg(not(any(target_os = "macos", target_os = "windows")))]
fn frontmost_is_reaper() -> bool {
    overlay_panel_linux::any_reaper_is_foreground()
}

/// A peer joined while the main window was unfocused. Returns whether the user
/// was really away (REAPER not in front either): only then does the webview
/// queue the "who's new" row flash for when they come back.
#[tauri::command]
fn join_unseen() -> bool {
    !frontmost_is_reaper()
}

/// A REAPER that is in a session: its control port, whether it hosts, and whether
/// files are on their way that leaving would cut off.
#[derive(Clone, Copy, serde::Deserialize)]
pub(crate) struct ActiveSession {
    port: u16,
    hosting: bool,
    transfer: bool,
}

/// Every connected REAPER in a session, pushed by the webview whenever that
/// changes. Read by the quit handler to leave each one (and confirm, if one
/// hosts) before the app exits.
pub(crate) static SESSION: std::sync::Mutex<Vec<ActiveSession>> = std::sync::Mutex::new(Vec::new());

#[tauri::command]
fn set_session_state(app: AppHandle, sessions: Vec<ActiveSession>) {
    *SESSION.lock().unwrap() = sessions;
    // A pending update's restart may have become possible (or not).
    updater::session_changed(&app);
}

/// The webview painted its first frame: show the (initially hidden) window.
#[tauri::command]
fn show_main_window(app: AppHandle) {
    if let Some(win) = app.get_webview_window("main") {
        let _ = win.show();
    }
}

/// Bring the main window forward from wherever it is (hidden, minimized,
/// behind REAPER): REAPER's "Open the ReaMesh app" action.
#[tauri::command]
fn focus_main_window(app: AppHandle) {
    if let Some(win) = app.get_webview_window("main") {
        let _ = win.show();
        let _ = win.unminimize();
        let _ = win.set_focus();
    }
}

/// Tell the extension to leave/stop the session over its control server,
/// presenting the run token like the webview does. Best-effort,
/// fire-and-forget.
fn send_leave(app: &AppHandle, port: u16) {
    use tungstenite::Message;
    use tungstenite::client::IntoClientRequest;
    let Some(token) = find_ctl_token(app, port) else {
        return;
    };
    let Ok(mut request) = format!("ws://127.0.0.1:{port}").into_client_request() else {
        return;
    };
    let Ok(protocol) = format!("reamesh.{token}").parse() else {
        return;
    };
    request
        .headers_mut()
        .insert("sec-websocket-protocol", protocol);
    // A bare `connect` has no timeout, and exit is already prevented by the
    // time we get here: a hung connect would leave an app that cannot be
    // quit at all. Loopback either answers immediately or is not there.
    let Ok(stream) = std::net::TcpStream::connect_timeout(
        &std::net::SocketAddr::from(([127, 0, 0, 1], port)),
        std::time::Duration::from_millis(1500),
    ) else {
        return;
    };
    let _ = stream.set_read_timeout(Some(std::time::Duration::from_millis(1500)));
    let _ = stream.set_write_timeout(Some(std::time::Duration::from_millis(1500)));
    if let Ok((mut socket, _)) = tungstenite::client(request, stream) {
        let _ = socket.send(Message::Text("{\"cmd\":\"leave\"}".to_string().into()));
        let _ = socket.flush();
    }
}

/// Allow the second exit pass after sending leave without another confirmation.
pub(crate) static QUIT_CONFIRMED: std::sync::atomic::AtomicBool = std::sync::atomic::AtomicBool::new(false);
/// A quit confirmation is already on screen. Without this a second Cmd+Q
/// stacks a second native dialog, since the first one prevented the exit.
static QUIT_PENDING: std::sync::atomic::AtomicBool = std::sync::atomic::AtomicBool::new(false);

/// Confirm quitting for both hosts and clients. Returns true to proceed.
///
/// Call off the main thread: the dialog plugin dispatches NSAlert to the main
/// run loop and blocks the calling thread. Presenting it directly from a
/// run-loop observer throws an Objective-C exception.
fn confirm_quit_while_hosting(app: &AppHandle, hosting: bool, transfer: bool) -> bool {
    if !hosting {
        return confirm_quit_as_client(app, transfer);
    }
    use tauri_plugin_dialog::{DialogExt, MessageDialogButtons, MessageDialogKind};
    let lang = resolved_lang(app);
    app.dialog()
        .message(quit_body(lang, "nativeQuitHostingBody", transfer))
        .title(tr(lang, "nativeQuitHostingTitle"))
        .kind(MessageDialogKind::Warning)
        .buttons(MessageDialogButtons::OkCancelCustom(
            tr(lang, "nativeQuitHostingConfirm").into(),
            tr(lang, "cancel").into(),
        ))
        .blocking_show()
}

/// A quit dialog's text, with a warning in front while files are on their way.
fn quit_body(lang: Lang, key: &str, transfer: bool) -> String {
    let body = tr(lang, key);
    if transfer { format!("{} {body}", tr(lang, "nativeQuitTransfer")) } else { body.to_string() }
}

/// Same, for a guest: quitting leaves the session they are in.
fn confirm_quit_as_client(app: &AppHandle, transfer: bool) -> bool {
    use tauri_plugin_dialog::{DialogExt, MessageDialogButtons, MessageDialogKind};
    let lang = resolved_lang(app);
    app.dialog()
        .message(quit_body(lang, "nativeQuitClientBody", transfer))
        .title(tr(lang, "nativeQuitClientTitle"))
        .kind(MessageDialogKind::Warning)
        .buttons(MessageDialogButtons::OkCancelCustom(
            tr(lang, "nativeQuitClientConfirm").into(),
            tr(lang, "cancel").into(),
        ))
        .blocking_show()
}

/// Build (or rebuild, after a language change) the macOS menu bar with a
/// Settings… item (Cmd+,) and a custom Quit that routes through the
/// ExitRequested handler. The Edit submenu is required for clipboard shortcuts
/// to work in inputs once a custom menu is set.
#[cfg(target_os = "macos")]
fn build_menu(app: &AppHandle) -> tauri::Result<()> {
    use tauri::menu::{MenuBuilder, MenuItemBuilder, PredefinedMenuItem, SubmenuBuilder};
    let lang = resolved_lang(app);
    let settings = MenuItemBuilder::with_id("settings", tr(lang, "menuSettings"))
        .accelerator("Cmd+,")
        .build(app)?;
    // Custom Quit (instead of the predefined item) so it routes through
    // on_menu_event → app.exit(0) → our ExitRequested handler, which stops
    // hosting before the app dies.
    let quit = MenuItemBuilder::with_id("quit", tr(lang, "menuQuit"))
        .accelerator("Cmd+Q")
        .build(app)?;
    // Custom About (instead of the predefined item) so it opens the native
    // about_window.m with build details, links and the app's own language.
    let about = MenuItemBuilder::with_id("about", tr(lang, "aboutTitle"))
        .build(app)?;
    let app_menu = SubmenuBuilder::new(app, "ReaMesh")
        .item(&about)
        .separator()
        .item(&settings)
        .separator()
        .item(&PredefinedMenuItem::services(
            app,
            Some(tr(lang, "menuServices")),
        )?)
        .separator()
        .item(&PredefinedMenuItem::hide(
            app,
            Some(tr(lang, "menuHide")),
        )?)
        .item(&PredefinedMenuItem::hide_others(
            app,
            Some(tr(lang, "menuHideOthers")),
        )?)
        .item(&PredefinedMenuItem::show_all(
            app,
            Some(tr(lang, "menuShowAll")),
        )?)
        .separator()
        .item(&quit)
        .build()?;
    let edit = SubmenuBuilder::new(app, tr(lang, "menuEdit"))
        .item(&PredefinedMenuItem::undo(
            app,
            Some(tr(lang, "menuUndo")),
        )?)
        .item(&PredefinedMenuItem::redo(
            app,
            Some(tr(lang, "menuRedo")),
        )?)
        .separator()
        .item(&PredefinedMenuItem::cut(
            app,
            Some(tr(lang, "menuCut")),
        )?)
        .item(&PredefinedMenuItem::copy(
            app,
            Some(tr(lang, "menuCopy")),
        )?)
        .item(&PredefinedMenuItem::paste(
            app,
            Some(tr(lang, "menuPaste")),
        )?)
        .item(&PredefinedMenuItem::select_all(
            app,
            Some(tr(lang, "menuSelectAll")),
        )?)
        .build()?;
    let window = SubmenuBuilder::new(app, tr(lang, "menuWindow"))
        .item(&PredefinedMenuItem::minimize(
            app,
            Some(tr(lang, "menuMinimize")),
        )?)
        .separator()
        .item(&PredefinedMenuItem::close_window(
            app,
            Some(tr(lang, "menuCloseWindow")),
        )?)
        .build()?;
    let menu = MenuBuilder::new(app)
        .items(&[&app_menu, &edit, &window])
        .build()?;
    app.set_menu(menu)?;
    Ok(())
}

#[cfg(target_os = "macos")]
fn settings_title(lang: Lang) -> &'static str {
    tr(lang, "settings")
}

/// Settings on macOS (ReaMesh → Settings…, Cmd+,): the webview screen Windows
/// shows inside the main window, in a window of its own as Mac apps have it.
/// A second Cmd+, brings the open one forward. It starts hidden and the
/// webview shows it once painted, like the main window.
#[cfg(target_os = "macos")]
fn open_settings_window(app: &AppHandle) {
    if let Some(win) = app.get_webview_window("settings") {
        let _ = win.unminimize();
        let _ = win.show();
        let _ = win.set_focus();
        return;
    }
    let built = tauri::WebviewWindowBuilder::new(
        app,
        "settings",
        tauri::WebviewUrl::App("index.html?settings=1".into()),
    )
    .title(settings_title(resolved_lang(app)))
    .inner_size(440.0, 640.0)
    .min_inner_size(380.0, 420.0)
    .resizable(true)
    .title_bar_style(tauri::TitleBarStyle::Overlay)
    .hidden_title(true)
    .background_color(tauri::window::Color(0x10, 0x10, 0x13, 0xff))
    .visible(false)
    .build();
    match built {
        // Show it anyway if the webview never reports in.
        Ok(win) => {
            std::thread::sleep(std::time::Duration::from_secs(2));
            if !win.is_visible().unwrap_or(true) {
                let _ = win.show();
                let _ = win.set_focus();
            }
        }
        Err(e) => eprintln!("[reamesh] opening the settings window: {e}"),
    }
}

/// Confirm quitting, leave the session, and allow the extension to process
/// the command before exiting. Confirmation runs on a background thread.
fn confirm_leave_then_exit(app: AppHandle, sessions: Vec<ActiveSession>) {
    use std::sync::atomic::Ordering;
    // Exit is already prevented at this point, so a second Cmd+Q while the
    // dialog is up would stack another native dialog on top of the first.
    if QUIT_PENDING.swap(true, Ordering::SeqCst) {
        return;
    }
    std::thread::spawn(move || {
        let transfer = sessions.iter().any(|s| s.transfer);
        if !confirm_quit_while_hosting(&app, sessions.iter().any(|s| s.hosting), transfer) {
            QUIT_PENDING.store(false, Ordering::SeqCst);
            return; // Exit was already prevented, so keep the app running.
        }
        for s in &sessions {
            send_leave(&app, s.port);
        }
        std::thread::sleep(std::time::Duration::from_millis(500));
        QUIT_CONFIRMED.store(true, Ordering::SeqCst);
        app.exit(0);
    });
}

/// `GDK_BACKEND` as this app was started with it, before `prepare_linux_env`.
#[cfg(not(any(target_os = "macos", target_os = "windows")))]
static GDK_BACKEND_BEFORE: std::sync::OnceLock<Option<std::ffi::OsString>> = std::sync::OnceLock::new();

#[cfg(not(any(target_os = "macos", target_os = "windows")))]
fn linux_env_before(key: &str) -> Option<std::ffi::OsString> {
    debug_assert_eq!(key, "GDK_BACKEND");
    GDK_BACKEND_BEFORE.get().cloned().flatten()
}

/// Linux: choices that have to be in the environment before GTK starts. Call
/// first thing, while this is the only thread.
#[cfg(not(any(target_os = "macos", target_os = "windows")))]
fn prepare_linux_env() {
    let set = |key: &str| std::env::var_os(key).is_some_and(|v| !v.is_empty());
    let _ = GDK_BACKEND_BEFORE.set(std::env::var_os("GDK_BACKEND"));
    // The HUD has to find REAPER's window, follow it and stay above it. Only
    // X11 lets one application do that with another's window, and REAPER is
    // an X11 client everywhere (through XWayland on a Wayland desktop). So
    // run on X11 too wherever an X server answers; a `GDK_BACKEND` the user
    // set wins.
    if !set("GDK_BACKEND") && set("DISPLAY") {
        std::env::set_var("GDK_BACKEND", "x11");
    }
    // WebKitGTK's DMA-BUF renderer leaves the window blank with NVIDIA's
    // driver.
    if !set("WEBKIT_DISABLE_DMABUF_RENDERER") && Path::new("/proc/driver/nvidia/version").exists() {
        std::env::set_var("WEBKIT_DISABLE_DMABUF_RENDERER", "1");
    }
}

#[cfg_attr(mobile, tauri::mobile_entry_point)]
pub fn run() {
    #[cfg(not(any(target_os = "macos", target_os = "windows")))]
    prepare_linux_env();
    let builder = tauri::Builder::default();
    // Single-instance goes first (plugins run in registration order). A
    // second launch, which is how Windows delivers a clicked `reamesh://`
    // link, hands its argv to the running app and exits; the deep-link
    // plugin's feature turns that argv into the same open-url event the
    // webview listens for everywhere. Bring the window forward so the
    // invite is actually seen. Release builds only: `tauri dev` shares the
    // bundle identifier with the installed app, so the lock would make the
    // dev build forward to it and exit silently.
    #[cfg(not(debug_assertions))]
    let builder = builder.plugin(tauri_plugin_single_instance::init(|app, _argv, _cwd| {
        if let Some(win) = app.get_webview_window("main") {
            let _ = win.unminimize();
            let _ = win.set_focus();
        }
    }));
    builder
        .plugin(tauri_plugin_deep_link::init())
        .plugin(tauri_plugin_updater::Builder::new().build())
        // Main window only (the HUD keeps its own position logic), and never
        // its visibility: the webview decides when to show it. On Windows the
        // main window can't be maximized (tauri.windows.conf.json), so a state
        // saved maximized by an older build must not bring it back.
        .plugin(
            tauri_plugin_window_state::Builder::new()
                .with_denylist(&["overlay"])
                .with_state_flags({
                    use tauri_plugin_window_state::StateFlags;
                    let flags = StateFlags::all() - StateFlags::VISIBLE;
                    #[cfg(windows)]
                    let flags = flags - StateFlags::MAXIMIZED;
                    flags
                })
                .build(),
        )
        .plugin(tauri_plugin_opener::init())
        .plugin(tauri_plugin_dialog::init())
        .invoke_handler(tauri::generate_handler![
            open_settings,
            reaper_status,
            reaper_media_default,
            install_extension,
            extension_stale,
            remove_extension,
            launch_reaper,
            portable_reaper,
            reaper_pid,
            focus_reaper,
            show_system_menu,
            reset_window_size,
            open_overlay,
            close_overlay,
            overlay_interactive,
            share_text,
            get_reaper_path,
            set_reaper_path,
            get_language,
            set_language,
            get_relays,
            set_relays,
            get_overlay_settings,
            set_overlay_settings,
            set_session_state,
            updater::update_state,
            updater::update_check,
            updater::update_restart,
            updater::get_update_auto,
            updater::set_update_auto,
            updater::get_update_channel,
            updater::set_update_channel,
            show_main_window,
            focus_main_window,
            join_unseen,
            installed_plugins,
            firewall_block,
            firewall_allowed,
            vpn_active,
            tailscale_active,
            open_firewall_settings,
            port_trouble,
            ctl_token,
            ctl_listening,
            ctl_changed,
            reset_network_identity,
            joined_projects,
            trash_joined_project,
            save_joined_copy,
            keep_joined_project,
            links::linked_projects,
            links::unlink_project,
            links::link_state,
            open_bluetooth_settings,
            local_network_asks,
            open_privacy_settings,
            build_info,
            nearby::nearby_state,
            nearby::set_nearby,
            nearby::nearby_scan,
            nearby::nearby_advertise
        ])
        .setup(|app| {
            #[cfg(target_os = "macos")]
            build_menu(app.handle())?;
            // Windows: point the `reamesh://` scheme at this executable so a
            // dev build or an unpackaged run handles invite links too (the
            // installer registers it as well). Linux likewise: a .deb brings
            // a desktop entry naming the scheme, an AppImage has none until
            // this writes one. macOS registers through the bundle's
            // Info.plist, which the bundler writes from tauri.conf.json.
            #[cfg(not(target_os = "macos"))]
            {
                use tauri_plugin_deep_link::DeepLinkExt;
                if let Err(e) = app.deep_link().register_all() {
                    eprintln!("[reamesh] deep link registration: {e}");
                }
            }
            nearby::init(app.handle());
            // Keep an installed extension matching this build (unless the
            // user removed it).
            maybe_auto_install(app.handle());
            updater::start(app.handle());
            // The main window starts hidden and the webview shows it once its
            // first frame is painted (no blank flash, and a restart after an
            // update comes back in one piece). Show it anyway if that never
            // arrives, so a broken frontend can't leave an invisible app.
            let handle = app.handle().clone();
            std::thread::spawn(move || {
                std::thread::sleep(std::time::Duration::from_secs(4));
                if let Some(win) = handle.get_webview_window("main") {
                    if !win.is_visible().unwrap_or(true) {
                        let _ = win.show();
                    }
                }
            });
            Ok(())
        })
        .on_menu_event(|app, event| {
            if event.id() == "settings" {
                // macOS opens Settings in a window of its own; other
                // platforms switch the main window to the Settings screen.
                #[cfg(target_os = "macos")]
                {
                    // Off the main thread: building a window from inside an
                    // event handler waits on the event loop it runs on.
                    let app = app.clone();
                    std::thread::spawn(move || open_settings_window(&app));
                }
                #[cfg(not(target_os = "macos"))]
                {
                    use tauri::Emitter;
                    if let Some(win) = app.get_webview_window("main") {
                        let _ = win.unminimize();
                        let _ = win.show();
                        let _ = win.set_focus();
                    }
                    let _ = app.emit("menu:settings", ());
                }
            } else if event.id() == "about" {
                #[cfg(target_os = "macos")]
                {
                    let app = app.clone();
                    let _ = app
                        .clone()
                        .run_on_main_thread(move || native_about::open(&app));
                }
            } else if event.id() == "quit" {
                // Funnel into the ExitRequested handler (stops hosting first).
                app.exit(0);
            }
        })
        .on_window_event(|window, event| {
            // Closing the main window quits the app (which closes the overlay);
            // the overlay window closing must not quit. Route through exit() so
            // the session is left/stopped first.
            if window.label() == "main" {
                if let tauri::WindowEvent::CloseRequested { api, .. } = event {
                    api.prevent_close();
                    window.app_handle().exit(0);
                }
            }
        })
        .build(tauri::generate_context!())
        .expect("error while building tauri application")
        .run(|app, event| {
            if let tauri::RunEvent::ExitRequested { api, .. } = event {
                use std::sync::atomic::Ordering;
                if QUIT_CONFIRMED.load(Ordering::SeqCst) {
                    return; // The leave was sent; allow the confirmed exit.
                }
                let sessions = SESSION.lock().unwrap().clone();
                // Not in a session: quit immediately (the OS tears the overlay
                // down with the process).
                if sessions.is_empty() {
                    return;
                }
                api.prevent_exit();
                // Confirm and leave on a background thread, then request exit again.
                // The dialog plugin dispatches to the main run loop; presenting
                // directly from this observer would throw an Objective-C exception.
                confirm_leave_then_exit(app.clone(), sessions);
            }
        });
}


/// Bridge to the native About window (src/about_window.m).
#[cfg(target_os = "macos")]
mod native_about {
    use super::{resolved_lang, tr, PROTO};
    use std::ffi::{c_char, c_void, CString};
    use std::sync::OnceLock;
    use tauri::{AppHandle, Emitter, Manager};

    /// The window's strings in the app's language (about_window.h).
    #[repr(C)]
    struct AboutText {
        title: *const c_char,
        version: *const c_char,
        tagline: *const c_char,
        build: *const c_char,
        protocol: *const c_char,
        source: *const c_char,
        credits: *const c_char,
        notice: *const c_char,
    }

    #[repr(C)]
    struct AboutInfo {
        ctx: *mut c_void,
        version: *const c_char,
        commit: *const c_char,
        build_time: i64,
        release: i32,
        proto: u32,
        locale: *const c_char,
        text: AboutText,
        icon_png: *const u8,
        icon_png_len: usize,
        show_credits: extern "C" fn(*mut c_void),
    }

    extern "C" {
        fn reamesh_about_open(info: AboutInfo);
    }

    // A dev binary isn't inside a .app, so it has no bundle icon to show.
    static ICON: &[u8] = include_bytes!("../../../proprietary/icons/128x128@2x.png");

    // Leaked once, so the pointer stays valid for the show_credits callback.
    static APP_PTR: OnceLock<usize> = OnceLock::new();

    // The acknowledgements are a screen of the main window (the list is long
    // and lives in the webview bundle): bring it forward and switch to it.
    extern "C" fn show_credits(ctx: *mut c_void) {
        let app = unsafe { &*(ctx as *const AppHandle) };
        if let Some(win) = app.get_webview_window("main") {
            let _ = win.unminimize();
            let _ = win.show();
            let _ = win.set_focus();
        }
        let _ = app.emit("menu:credits", ());
    }

    /// Main thread only.
    pub fn open(app: &AppHandle) {
        let ptr = *APP_PTR.get_or_init(|| Box::into_raw(Box::new(app.clone())) as usize);
        // "0.1.0 Beta": the channel this install follows rides with the number.
        let version = CString::new(format!(
            "{} {}",
            app.package_info().version,
            crate::updater::load_channel(app).label()
        ))
        .unwrap_or_default();
        let commit = CString::new(env!("REAMESH_COMMIT")).unwrap_or_default();
        let lang = resolved_lang(app);
        let text = |key: &str| CString::new(tr(lang, key)).unwrap_or_default();
        let locale = CString::new(lang).unwrap_or_default();
        let release = !cfg!(debug_assertions);
        let title = text("aboutTitle");
        let version_label = text("aboutVersion");
        let tagline = text("aboutTagline");
        let build = text(if release { "releaseBuild" } else { "devBuild" });
        let protocol = text("aboutProtocol");
        let source = text("sourceCode");
        let credits = text("credits");
        let notice = text("cockosNotice");
        let info = AboutInfo {
            ctx: ptr as *mut c_void,
            version: version.as_ptr(),
            commit: commit.as_ptr(),
            build_time: env!("REAMESH_BUILD_TIME").parse().unwrap_or(0),
            release: release as i32,
            proto: PROTO,
            locale: locale.as_ptr(),
            text: AboutText {
                title: title.as_ptr(),
                version: version_label.as_ptr(),
                tagline: tagline.as_ptr(),
                build: build.as_ptr(),
                protocol: protocol.as_ptr(),
                source: source.as_ptr(),
                credits: credits.as_ptr(),
                notice: notice.as_ptr(),
            },
            icon_png: ICON.as_ptr(),
            icon_png_len: ICON.len(),
            show_credits,
        };
        unsafe { reamesh_about_open(info) };
    }
}

/// Bridge to the native overlay panel (src/overlay_panel.m). It turns the Tauri
/// overlay window into a non-activating panel that follows REAPER's window and
/// shows only while REAPER is frontmost; all of that state lives on the ObjC
/// side. Must be called on the main thread.
#[cfg(target_os = "macos")]
mod native_overlay {
    use std::ffi::c_void;
    use tauri::WebviewWindow;

    extern "C" {
        fn reamesh_overlay_attach(ns_window: *mut c_void, width: f64, reaper_pid: i32);
        fn reamesh_overlay_detach();
        fn reamesh_overlay_set_interactive(on: i32) -> i32;
        fn reamesh_overlay_set_remember(on: i32);
    }

    /// `reaper_pid` pins the HUD to one REAPER instance (0 = follow whichever
    /// one is found first, the pre-instance-switcher behaviour).
    pub fn attach(win: &WebviewWindow, reaper_pid: u32) {
        if let Ok(ns) = win.ns_window() {
            unsafe { reamesh_overlay_attach(ns, super::OVERLAY_WIDTH, reaper_pid as i32) };
        }
    }

    pub fn detach() {
        unsafe { reamesh_overlay_detach() };
    }

    pub fn set_remember(on: bool) {
        unsafe { reamesh_overlay_set_remember(on as i32) };
    }

    pub fn set_interactive(on: bool) -> bool {
        unsafe { reamesh_overlay_set_interactive(on as i32) != 0 }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn tailscale_is_told_apart_from_other_tunnels() {
        let is = |name: &str, ip: &str| is_tailscale(name, ip.parse().unwrap());
        assert!(is("utun4", "fd7a:115c:a1e0::9c01:2b3d"));
        assert!(is("tailscale0", "100.101.12.7"));
        assert!(is("Tailscale", "100.64.0.1"));
        // Another VPN, a carrier's range on an ordinary interface, the same
        // interface before it has an address of its own, someone's own ULA.
        assert!(!is("utun4", "100.96.0.3"));
        assert!(!is("en0", "100.70.1.1"));
        assert!(!is("Tailscale", "169.254.83.107"));
        assert!(!is("tailscale0", "100.128.0.1"));
        assert!(!is("en0", "fd12:3456:789a::1"));
    }

    #[test]
    fn a_reaper_version_is_read_however_it_is_written() {
        assert_eq!(version_label("7.74 ").as_deref(), Some("7.74"));
        assert_eq!(version_label("7.74.0_f360e53u").as_deref(), Some("7.74"));
        assert_eq!(version_label("7.08+dev1230\n").as_deref(), Some("7.08"));
        assert_eq!(version_label("7"), None);
        assert_eq!(version_label("v7.74"), None);
        assert_eq!(version_label(""), None);
    }

    #[test]
    fn a_noted_version_counts_until_a_newer_program_arrives() {
        let dir = std::env::temp_dir().join(format!("reamesh-rev-{}", std::process::id()));
        fs::create_dir_all(&dir).unwrap();
        let (note, program) = (dir.join("reaper-install-rev.txt"), dir.join("reaper"));
        assert_eq!(noted_version(&dir, None), None);
        fs::write(&program, b"x").unwrap();
        std::thread::sleep(Duration::from_millis(20));
        fs::write(&note, b"7.08 ").unwrap();
        assert_eq!(noted_version(&dir, Some(&program)).as_deref(), Some("7.08"));
        assert_eq!(noted_version(&dir, None).as_deref(), Some("7.08"));
        std::thread::sleep(Duration::from_millis(20));
        fs::write(&program, b"y").unwrap();
        assert_eq!(noted_version(&dir, Some(&program)), None);
        fs::remove_dir_all(&dir).unwrap();
    }

    #[test]
    fn a_portable_reaper_is_told_by_the_settings_next_to_it() {
        let dir = std::env::temp_dir().join(format!("reamesh-portable-{}", std::process::id()));
        let bundled = dir.join("REAPER.app/Contents/MacOS/REAPER");
        fs::create_dir_all(bundled.parent().unwrap()).unwrap();
        assert_eq!(portable_dir(&bundled), None);
        fs::write(dir.join("reaper.ini"), b"").unwrap();
        assert_eq!(portable_dir(&bundled).as_deref(), Some(dir.as_path()));
        assert_eq!(portable_dir(&dir.join("reaper")).as_deref(), Some(dir.as_path()));
        fs::remove_dir_all(&dir).unwrap();
    }

    #[test]
    fn an_install_error_names_its_reason() {
        let e = |k: std::io::ErrorKind| write_error(&k.into());
        assert_eq!(e(std::io::ErrorKind::PermissionDenied), "no_permission");
        assert_eq!(e(std::io::ErrorKind::ReadOnlyFilesystem), "no_permission");
        assert_eq!(e(std::io::ErrorKind::NotFound), "folder_gone");
        assert_eq!(e(std::io::ErrorKind::BrokenPipe), "other");
        assert_eq!(coded("folder_gone", "/x"), "folder_gone: /x");
    }

    #[test]
    fn an_identity_reset_takes_every_instance_key_and_no_lock() {
        let dir = std::env::temp_dir().join(format!("reamesh-identity-{}", std::process::id()));
        fs::create_dir_all(&dir).unwrap();
        let keep = ["reamesh-identity.key.lock", "reamesh-identity.2.key.lock", "reamesh-identity.x.key", "reaper.ini"];
        let gone = ["reamesh-identity.key", "reamesh-identity.2.key", "reamesh-identity.8.key"];
        for name in keep.iter().chain(&gone) {
            fs::write(dir.join(name), b"x").unwrap();
        }
        assert!(remove_identity_files(&dir).unwrap());
        for name in keep {
            assert!(dir.join(name).is_file(), "{name}");
        }
        for name in gone {
            assert!(!dir.join(name).exists(), "{name}");
        }
        // Nothing left to reset, and a folder that isn't there is no error.
        assert!(!remove_identity_files(&dir).unwrap());
        fs::remove_dir_all(&dir).unwrap();
        assert!(!remove_identity_files(&dir).unwrap());
    }

    #[test]
    fn a_new_token_file_ends_the_wait_for_reaper() {
        let dir = std::env::temp_dir().join(format!("reamesh-stamps-{}", std::process::id()));
        fs::create_dir_all(&dir).unwrap();
        let paths = [(47415, dir.join("a")), (47415, dir.join("b")), (47416, dir.join("c"))];
        let long = Duration::from_secs(30);

        // Nothing there and nothing seen: waits its time out.
        let short = Duration::from_millis(150);
        assert!(wait_ctl_changed(&paths, &CtlStamps::new(), short).is_empty());

        // A file left by an earlier run is reported once, then waited on.
        fs::write(&paths[0].1, b"old").unwrap();
        let old = wait_ctl_changed(&paths, &CtlStamps::new(), long);
        assert_eq!(old.keys().copied().collect::<Vec<_>>(), [47415]);
        assert_eq!(wait_ctl_changed(&paths, &old, short), old);

        // The next run replaces it, or writes to another of the port's places.
        for path in [&paths[0].1, &paths[1].1] {
            let seen = ctl_stamps(&paths);
            let (path, tmp) = (path.clone(), dir.join("new.tmp"));
            let writer = std::thread::spawn(move || {
                std::thread::sleep(Duration::from_millis(200));
                fs::write(&tmp, b"new").unwrap();
                fs::rename(&tmp, path).unwrap();
            });
            let start = Instant::now();
            let now = wait_ctl_changed(&paths, &seen, long);
            assert_ne!(now[&47415], seen[&47415]);
            assert!(start.elapsed() < Duration::from_secs(10));
            writer.join().unwrap();
        }

        // The webview hands back what it got, port numbers as object keys.
        let now = ctl_stamps(&paths);
        let json = serde_json::to_value(&now).unwrap();
        assert_eq!(serde_json::from_value::<CtlStamps>(json).unwrap(), now);
        fs::remove_dir_all(&dir).unwrap();
    }

    #[test]
    fn the_local_network_setting_came_with_macos_15() {
        assert!(!asks_for_local_network("14.7.1\n"));
        assert!(asks_for_local_network("15.0\n"));
        assert!(asks_for_local_network("27.0.1"));
        assert!(!asks_for_local_network(""));
    }

    #[test]
    fn a_joined_folder_is_a_bare_name_inside_the_root() {
        let root = std::env::temp_dir().join(format!("reamesh-joined-{}", std::process::id()));
        fs::create_dir_all(root.join("Song-0f3a")).unwrap();
        fs::write(root.join("a-file"), b"x").unwrap();
        assert_eq!(joined_folder(&root, "Song-0f3a").unwrap(), root.join("Song-0f3a"));
        for bad in ["", ".", "..", ".hidden", "../x", "a/b", r"a\b", r"C:\x", "/x", "a-file", "missing"] {
            assert!(joined_folder(&root, bad).is_err(), "{bad}");
        }
        let _ = fs::remove_dir_all(&root);
    }

    #[test]
    fn vst_cache_lines_become_rpp_display_names() {
        let text = "[vstcache]\n\
            reacomp.dll=00C4E8BC8743DD01,1919247213,ReaComp (Cockos)\n\
            reasyndr.dll=00A89AAE8743DD01,1919251300,ReaSynDr (Cockos) (4 out)!!!VSTi\n\
            Serum.vst3=80AE3D4F99B4DB01,789468119{ABCDEF01,Serum (Xfer Records)!!!VSTi\n\
            Odd.VST3<5653=000AAB789AB4DB01,1261872463{ABCD,Comma, Name (Vendor)\n\
            broken.dll=0011223344556677,0,\n\
            nothing\n";
        let mut out = Vec::new();
        vst_cache_names_from(text, &mut out);
        assert_eq!(
            out,
            vec![
                "VST: ReaComp (Cockos)".to_string(),
                "VSTi: ReaSynDr (Cockos) (4 out)".to_string(),
                "VST3i: Serum (Xfer Records)".to_string(),
                "VST3: Comma, Name (Vendor)".to_string(),
            ]
        );
    }

    #[test]
    fn au_cache_keys_become_rpp_display_names() {
        let text = "[auplugins]\nApple: AUDelay=<!inst>\nMeldaProduction: MAGC=<!inst>\nOddOne=1\n";
        let mut out = Vec::new();
        au_cache_names_from(text, &mut out);
        assert_eq!(
            out,
            vec![
                "AU: AUDelay (Apple)".to_string(),
                "AU: MAGC (MeldaProduction)".to_string(),
                "AU: OddOne".to_string(),
            ]
        );
    }

    #[test]
    fn clap_cache_lines_become_rpp_display_names() {
        let text = "[lsp-plugins-clap.clap]\n\
            _=80E6DCBADB35DA0180E3F1EB6574DD01\n\
            in.lsp-plug.comp_mono=0|Compressor Mono (LSP CLAP)\n\
            in.lsp-plug.multisampler_x12=1|Multi-Sampler x12 Stereo (LSP CLAP)\n\
            com.example.named=0|CLAPi: Already Named (Vendor)\n\
            com.example.comma=2,Older, Separator (Vendor)\n\
            com.example.empty=0|\n";
        let mut out = Vec::new();
        clap_cache_names_from(text, &mut out);
        assert_eq!(
            out,
            vec![
                "CLAP: Compressor Mono (LSP CLAP)".to_string(),
                "CLAPi: Multi-Sampler x12 Stereo (LSP CLAP)".to_string(),
                "CLAPi: Already Named (Vendor)".to_string(),
                "CLAP: Older, Separator (Vendor)".to_string(),
            ]
        );
    }

    #[test]
    fn a_linux_process_start_is_boot_time_plus_ticks() {
        // The name holds spaces and a ")": fields count from the last one.
        let stat = "4242 (re) aper (x)) S 1 4242 4242 0 -1 4194304 100 0 0 0 5 6 0 0 20 0 9 0 123456 1000 200 18446744073709551615";
        let boot = "cpu  1 2 3\nbtime 1700000000\nprocesses 99\n";
        let started = process_started_from(stat, boot, 100).unwrap();
        assert_eq!(started, UNIX_EPOCH + Duration::from_millis(1_700_000_000_000 + 1_234_560));
        assert!(process_started_from("no parenthesis", boot, 100).is_none());
        assert!(process_started_from(stat, "cpu 1\n", 100).is_none());
        assert!(process_started_from(stat, boot, 0).is_none());
    }

    #[test]
    fn inner_pid_reads_the_innermost_namespace() {
        assert_eq!(inner_pid("Name:\treaper\nNSpid:\t38333\t2\n"), Some(2));
        assert_eq!(inner_pid("NSpid:\t38333\t17\t2\n"), Some(2));
        assert_eq!(inner_pid("Name:\treaper\nNSpid:\t38333\n"), None, "not namespaced");
        assert_eq!(inner_pid("Name:\treaper\n"), None);
    }

    #[test]
    fn firewall_rules_split_into_block_and_allow() {
        let exe = r"C:\Program Files\REAPER (x64)\reaper.exe";
        let allow = format!("    {{A}}    REG_SZ    v2.33|Action=Allow|Active=TRUE|Dir=In|Protocol=6|Profile=Private|App={exe}|Name=reaper.exe|\n");
        let block = format!("    {{B}}    REG_SZ    v2.33|Action=Block|Active=TRUE|Dir=In|Protocol=17|Profile=Public|App={exe}|Name=reaper.exe|\n");
        let off = "    {C}    REG_SZ    v2.33|Action=Allow|Active=FALSE|Dir=In|App=C:/REAPER/reaper.exe|\n";
        assert_eq!(parse_reaper_firewall(""), ReaperFirewall::default());
        assert_eq!(parse_reaper_firewall(off), ReaperFirewall::default());
        assert_eq!(parse_reaper_firewall(&allow), ReaperFirewall { block: None, allowed: true });
        let both = parse_reaper_firewall(&format!("{allow}{block}"));
        assert!(both.allowed);
        assert_eq!(both.block.as_deref(), Some(exe));
    }
}

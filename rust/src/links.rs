//! Several connections to one peer.
//!
//! They are normal: TCP next to QUIC, both sides dialing each other, a relayed
//! connection next to a hole-punched one. Gossipsub keeps one queue per peer
//! that any of its connections may empty, and says which topics it is on over
//! the first connection only. So when a peer lost its connections and this side
//! doesn't know (this process stood still, a network went away without a word),
//! the peer comes back on a second connection while everything meant for it goes
//! into the dead first one, and it never learns that this side is on the topic.
//! A dead connection can last: QUIC waits three probe timeouts, which a pause of
//! 16s stretches to about 55s, and TCP waits for minutes.
//!
//! `Links` finds the dead connections, `Greeting` says the topics again once
//! one is gone.

use std::collections::HashMap;
use std::ops::{Deref, DerefMut};
use std::task::{Context, Poll};
use std::time::{Duration, Instant};

use libp2p::core::transport::PortUse;
use libp2p::core::{ConnectedPoint, Endpoint};
use libp2p::swarm::behaviour::ConnectionEstablished;
use libp2p::swarm::{
    ConnectionDenied, ConnectionId, FromSwarm, NetworkBehaviour, THandler, THandlerInEvent,
    THandlerOutEvent, ToSwarm,
};
use libp2p::{Multiaddr, PeerId, gossipsub};

/// How long an overdue connection still has to answer once a newer one to the
/// same peer did.
const GRACE: Duration = Duration::from_secs(3);

struct Link {
    id: ConnectionId,
    /// The last answer over this connection.
    heard: Instant,
    /// When a newer connection to the same peer answered while this one's next
    /// ping was already due.
    passed: Option<Instant>,
}

/// Which connections to a peer still carry anything, oldest first.
#[derive(Default)]
pub struct Links(HashMap<PeerId, Vec<Link>>);

impl Links {
    pub fn up(&mut self, peer: PeerId, id: ConnectionId, now: Instant) {
        self.0.entry(peer).or_default().push(Link { id, heard: now, passed: None });
        self.heard(&peer, id, now);
    }

    pub fn down(&mut self, peer: &PeerId, id: ConnectionId) {
        if let Some(links) = self.0.get_mut(peer) {
            links.retain(|l| l.id != id);
            if links.is_empty() {
                self.0.remove(peer);
            }
        }
    }

    /// The peer answered over this connection.
    pub fn heard(&mut self, peer: &PeerId, id: ConnectionId, now: Instant) {
        let Some(links) = self.0.get_mut(peer) else { return };
        let Some(at) = links.iter().position(|l| l.id == id) else { return };
        links[at].heard = now;
        links[at].passed = None;
        for older in &mut links[..at] {
            if now.duration_since(older.heard) >= crate::PING_INTERVAL {
                older.passed.get_or_insert(now);
            }
        }
    }

    /// This process stood still: what came in meanwhile is only read now, so
    /// every connection gets its time again.
    pub fn woke(&mut self, now: Instant) {
        for l in self.0.values_mut().flatten() {
            if l.passed.is_some() {
                l.passed = Some(now);
            }
        }
    }

    /// Takes out the dead connections. The newest one to a peer is never among
    /// them, nor is any while the whole peer is silent.
    pub fn take_dead(&mut self, now: Instant) -> Vec<(PeerId, ConnectionId)> {
        let mut dead = Vec::new();
        for (peer, links) in &mut self.0 {
            links.retain(|l| {
                let gone = l.passed.is_some_and(|at| now.duration_since(at) >= GRACE);
                if gone {
                    dead.push((*peer, l.id));
                }
                !gone
            });
        }
        dead
    }
}

/// Gossipsub that tells a peer its topics again when one of several connections
/// to it closes. The peer may have come back on the one that is left and heard
/// nothing yet; one that did hear them takes it as no news.
pub struct Greeting {
    inner: gossipsub::Behaviour,
    conns: HashMap<PeerId, Vec<(ConnectionId, ConnectedPoint)>>,
}

impl Greeting {
    pub fn new(inner: gossipsub::Behaviour) -> Self {
        Self { inner, conns: HashMap::new() }
    }

    pub fn greet(&mut self, peer: &PeerId) {
        let Some((id, endpoint)) = self.conns.get(peer).and_then(|c| c.last()) else { return };
        // All gossipsub does with a first connection is to send its topics.
        self.inner.on_swarm_event(FromSwarm::ConnectionEstablished(ConnectionEstablished {
            peer_id: *peer,
            connection_id: *id,
            endpoint,
            failed_addresses: &[],
            other_established: 0,
        }));
    }
}

impl Deref for Greeting {
    type Target = gossipsub::Behaviour;
    fn deref(&self) -> &Self::Target {
        &self.inner
    }
}

impl DerefMut for Greeting {
    fn deref_mut(&mut self) -> &mut Self::Target {
        &mut self.inner
    }
}

impl NetworkBehaviour for Greeting {
    type ConnectionHandler = THandler<gossipsub::Behaviour>;
    type ToSwarm = gossipsub::Event;

    fn handle_pending_inbound_connection(
        &mut self,
        id: ConnectionId,
        local: &Multiaddr,
        remote: &Multiaddr,
    ) -> Result<(), ConnectionDenied> {
        self.inner.handle_pending_inbound_connection(id, local, remote)
    }

    fn handle_established_inbound_connection(
        &mut self,
        id: ConnectionId,
        peer: PeerId,
        local: &Multiaddr,
        remote: &Multiaddr,
    ) -> Result<THandler<Self>, ConnectionDenied> {
        self.inner.handle_established_inbound_connection(id, peer, local, remote)
    }

    fn handle_pending_outbound_connection(
        &mut self,
        id: ConnectionId,
        peer: Option<PeerId>,
        addrs: &[Multiaddr],
        role: Endpoint,
    ) -> Result<Vec<Multiaddr>, ConnectionDenied> {
        self.inner.handle_pending_outbound_connection(id, peer, addrs, role)
    }

    fn handle_established_outbound_connection(
        &mut self,
        id: ConnectionId,
        peer: PeerId,
        addr: &Multiaddr,
        role: Endpoint,
        port_use: PortUse,
    ) -> Result<THandler<Self>, ConnectionDenied> {
        self.inner.handle_established_outbound_connection(id, peer, addr, role, port_use)
    }

    fn on_swarm_event(&mut self, event: FromSwarm) {
        self.inner.on_swarm_event(event);
        match event {
            FromSwarm::ConnectionEstablished(e) => {
                self.conns.entry(e.peer_id).or_default().push((e.connection_id, e.endpoint.clone()));
            }
            FromSwarm::ConnectionClosed(e) => {
                let Some(conns) = self.conns.get_mut(&e.peer_id) else { return };
                conns.retain(|(id, _)| *id != e.connection_id);
                if conns.is_empty() {
                    self.conns.remove(&e.peer_id);
                } else {
                    self.greet(&e.peer_id);
                }
            }
            _ => {}
        }
    }

    fn on_connection_handler_event(
        &mut self,
        peer: PeerId,
        id: ConnectionId,
        event: THandlerOutEvent<Self>,
    ) {
        self.inner.on_connection_handler_event(peer, id, event);
    }

    fn poll(&mut self, cx: &mut Context<'_>) -> Poll<ToSwarm<Self::ToSwarm, THandlerInEvent<Self>>> {
        self.inner.poll(cx)
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::{Behaviour, BehaviourEvent, Reamesh};
    use libp2p::futures::StreamExt;
    use libp2p::identity::Keypair;
    use libp2p::swarm::SwarmEvent;
    use libp2p::swarm::dial_opts::{DialOpts, PeerCondition};
    use libp2p::{PeerId, Swarm};
    use tokio::runtime::{Builder, Runtime};
    use yrs::updates::decoder::Decode;
    use yrs::Transact;
    use yrs::types::ToJson;

    const S: Duration = Duration::from_secs(1);

    fn two() -> (Links, PeerId, ConnectionId, ConnectionId, Instant) {
        (
            Links::default(),
            PeerId::random(),
            ConnectionId::new_unchecked(1),
            ConnectionId::new_unchecked(2),
            Instant::now(),
        )
    }

    #[test]
    fn a_silent_connection_goes_once_a_newer_one_works() {
        let (mut l, p, old, new, t) = two();
        l.up(p, old, t);
        l.up(p, new, t + 17 * S);
        l.woke(t + 17 * S);
        assert!(l.take_dead(t + 19 * S).is_empty(), "it has a moment to answer");
        assert_eq!(l.take_dead(t + 20 * S), [(p, old)]);
        assert!(l.take_dead(t + 60 * S).is_empty(), "named once, and never the newest");
    }

    #[test]
    fn connections_that_answer_stay() {
        let (mut l, p, old, new, t) = two();
        l.up(p, old, t);
        l.up(p, new, t + S);
        for i in 1..20 {
            let at = t + 5 * i * S;
            l.heard(&p, new, at);
            assert!(l.take_dead(at + S).is_empty());
            l.heard(&p, old, at + 2 * S);
            assert!(l.take_dead(at + 4 * S).is_empty());
        }
    }

    #[test]
    fn a_pause_on_either_side_closes_nothing() {
        let (mut l, p, old, new, t) = two();
        l.up(p, old, t);
        l.up(p, new, t);
        // The peer stood still and answers again, over the newer one first.
        assert!(l.take_dead(t + 30 * S).is_empty());
        l.heard(&p, new, t + 30 * S);
        assert!(l.take_dead(t + 31 * S).is_empty());
        l.heard(&p, old, t + 31 * S);
        // We did, with the older one's answer still unread.
        l.heard(&p, new, t + 36 * S);
        l.woke(t + 60 * S);
        assert!(l.take_dead(t + 60 * S).is_empty());
        assert_eq!(l.take_dead(t + 63 * S), [(p, old)]);
    }

    fn a_host() -> (Box<Reamesh>, tempfile::TempDir) {
        crate::set_loopback_only(true);
        let dir = tempfile::tempdir().unwrap();
        std::fs::write(dir.path().join("Song.rpp"), "<REAPER_PROJECT 0.1\n>\n").unwrap();
        let host = Reamesh::host("Links", dir.path().to_str().unwrap(), "Song.rpp", "").unwrap();
        while host.listen_addrs().len() < 2 {
            std::thread::sleep(S / 50);
        }
        (host, dir)
    }

    fn topic(host: &Reamesh) -> gossipsub::IdentTopic {
        let status: serde_json::Value = serde_json::from_str(&host.status_json()).unwrap();
        crate::session_topic(status["session_id"].as_str().unwrap())
    }

    /// Runs its tasks only inside `block_on`: whatever lives in it stands still otherwise.
    fn runtime() -> Runtime {
        Builder::new_current_thread().enable_all().build().unwrap()
    }

    /// A guest's network half, connected to the host over each of `transports`.
    fn guest(rt: &Runtime, key: &Keypair, host: &Reamesh, transports: &[&str]) -> Swarm<Behaviour> {
        rt.block_on(async {
            let mut swarm = crate::build_swarm_as(key.clone(), crate::Role::Client).unwrap().0;
            for addr in host.listen_addrs().iter().filter(|a| transports.iter().any(|t| a.contains(t))) {
                let to = DialOpts::peer_id(host.local_peer_id.parse().unwrap())
                    .condition(PeerCondition::Always)
                    .addresses(vec![addr.parse().unwrap()])
                    .allocate_new_port()
                    .build();
                swarm.dial(to).unwrap();
            }
            swarm
        })
    }

    /// Runs the guest until it knows the host is on the topic, and with `state`
    /// until it has the session's state from it as well.
    fn hears(rt: &Runtime, guest: &mut Swarm<Behaviour>, host: &Reamesh, state: bool, within: Duration) -> bool {
        let (mut on_topic, mut has_state) = (false, !state);
        let topic = topic(host).hash();
        rt.block_on(async {
            tokio::time::timeout(within, async {
                while !(on_topic && has_state) {
                    match guest.select_next_some().await {
                        SwarmEvent::Behaviour(BehaviourEvent::Gossipsub(gossipsub::Event::Subscribed { peer_id, topic: t }))
                            if t == topic && peer_id.to_string() == host.local_peer_id =>
                        {
                            on_topic = true
                        }
                        SwarmEvent::Behaviour(BehaviourEvent::Gossipsub(gossipsub::Event::Message { message, .. }))
                            if message.data.first() == Some(&crate::TAG_AUTHORITATIVE) =>
                        {
                            has_state = true
                        }
                        _ => {}
                    }
                }
            })
            .await
            .is_ok()
        })
    }

    #[test]
    fn a_guest_back_beside_its_dead_connection_hears_the_host() {
        let (host, _dir) = a_host();
        let key = Keypair::generate_ed25519();
        let (before, after) = (runtime(), runtime());
        let mut first = guest(&before, &key, &host, &["/tcp/"]);
        before.block_on(async { first.behaviour_mut().gossipsub.subscribe(&topic(&host)) }).unwrap();
        assert!(hears(&before, &mut first, &host, true, 10 * S));
        // From here on nothing answers over that connection, and it stays open.
        std::thread::sleep(crate::PING_INTERVAL);
        let mut second = guest(&after, &key, &host, &["/tcp/"]);
        after.block_on(async { second.behaviour_mut().gossipsub.subscribe(&topic(&host)) }).unwrap();
        assert!(hears(&after, &mut second, &host, true, crate::OWNER_GONE_TIMEOUT), "a guest gives up by now");
    }

    #[test]
    fn an_update_that_had_to_wait_still_arrives() {
        let (host, _dir) = a_host();
        let rt = runtime();
        let mut guest = guest(&rt, &Keypair::generate_ed25519(), &host, &["/tcp/"]);
        rt.block_on(async { guest.behaviour_mut().gossipsub.subscribe(&topic(&host)) }).unwrap();
        assert!(hears(&rt, &mut guest, &host, true, 10 * S));
        let push = |fields: serde_json::Value| {
            host.push_local(&serde_json::json!({ "tracks": { "{G}": fields } }).to_string());
        };
        // More than the line takes while nobody reads, and small ones behind it.
        let mut noise = vec![0; 6 << 20];
        blake3::Hasher::new().finalize_xof().fill(&mut noise);
        let noise: String = noise.iter().map(|b| format!("{b:02x}")).collect();
        push(serde_json::json!({ "present": true, "fxchain": noise }));
        push(serde_json::json!({ "vol": 0.25 }));
        std::thread::sleep(6 * S);
        // A lost update holds back all that come after it.
        push(serde_json::json!({ "vol": 0.5 }));
        let doc = yrs::Doc::new();
        let tracks = doc.get_or_insert_map("tracks");
        let arrived = rt.block_on(async {
            tokio::time::timeout(10 * S, async {
                loop {
                    let SwarmEvent::Behaviour(BehaviourEvent::Gossipsub(gossipsub::Event::Message { message, .. })) =
                        guest.select_next_some().await
                    else {
                        continue;
                    };
                    let data = crate::inflate_session_msg(message.data, crate::MAX_INFLATED_GOSSIP).unwrap();
                    if data.first() == Some(&crate::TAG_AUTHORITATIVE) {
                        let update = yrs::Update::decode_v1(&data[1..]).unwrap();
                        doc.transact_mut().apply_update(update).unwrap();
                        if tracks.to_json(&doc.transact()).to_string().contains("0.5") {
                            break;
                        }
                    }
                }
            })
            .await
        });
        assert!(arrived.is_ok(), "the guest is cut off from everything that comes");
    }

    #[test]
    fn two_working_connections_both_stay() {
        let (host, _dir) = a_host();
        let rt = runtime();
        let mut both = guest(&rt, &Keypair::generate_ed25519(), &host, &["/tcp/", "/quic-v1"]);
        let (mut up, mut closed) = (0, 0);
        rt.block_on(async {
            let _ = tokio::time::timeout(crate::PING_INTERVAL + 2 * GRACE, async {
                loop {
                    match both.select_next_some().await {
                        SwarmEvent::ConnectionEstablished { .. } => up += 1,
                        SwarmEvent::ConnectionClosed { .. } => closed += 1,
                        _ => {}
                    }
                }
            })
            .await;
        });
        assert_eq!((up, closed), (2, 0));
    }

    #[test]
    fn a_guest_who_comes_and_goes_between_two_ticks_leaves_the_list() {
        let (host, _dir) = a_host();
        let rt = runtime();
        let key = Keypair::generate_ed25519();
        let me = key.public().to_peer_id().to_string();
        let topic = topic(&host);
        let mut guest = guest(&rt, &key, &host, &["/tcp/"]);
        assert!(hears(&rt, &mut guest, &host, false, 10 * S));
        let listed = || host.shared.peers_info.lock().unwrap().contains_key(&me);
        let beacon = || {
            let mut b = vec![crate::TAG_PRESENCE];
            b.extend(serde_json::json!({ "name": "Lena", "mac": crate::presence_mac("", &me) }).to_string().bytes());
            b
        };
        rt.block_on(async {
            let gossip = &mut guest.behaviour_mut().gossipsub;
            gossip.subscribe(&topic).unwrap();
            gossip.publish(topic.clone(), beacon()).unwrap();
            while !listed() {
                let _ = tokio::time::timeout(S / 200, guest.select_next_some()).await;
            }
            let gossip = &mut guest.behaviour_mut().gossipsub;
            gossip.unsubscribe(&topic);
            // One that the farewell overtook.
            gossip.publish(topic.clone(), beacon()).unwrap();
            let _ = tokio::time::timeout(S, async { loop { guest.select_next_some().await; } }).await;
        });
        assert!(!listed());
    }
}

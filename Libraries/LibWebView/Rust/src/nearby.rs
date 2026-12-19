/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

use std::collections::{HashMap, VecDeque};
use std::ffi::c_void;
use std::io::{self, Read, Write};
use std::net::{IpAddr, Ipv4Addr, SocketAddr, TcpListener, TcpStream, UdpSocket};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::mpsc::{self, Receiver, SyncSender, TryRecvError};
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};

use base64::Engine;
use base64::engine::general_purpose::STANDARD as BASE64;
use rustls::pki_types::{CertificateDer, PrivatePkcs8KeyDer, ServerName};
use rustls::{ClientConfig, ClientConnection, Connection, RootCertStore, ServerConfig, ServerConnection};
use serde_json::{Value, json};
use socket2::{Domain, Protocol, Socket, Type};

use crate::ffi_bytes::FfiBytes;

const DISCOVERY_PORT: u16 = 45971;
const LOCAL_PORTS: std::ops::Range<u16> = 45972..46004;
const MAX_PEERS: usize = 32;
const MAX_MESSAGE: usize = 8192;
const MAX_FRAME: usize = MAX_MESSAGE * 6 + 128;
const PEER_TTL: Duration = Duration::from_secs(4);
const SCAN_TIMEOUT: Duration = Duration::from_secs(120);
const HANDSHAKE_TIMEOUT: Duration = Duration::from_secs(15);
const MATCH_TIMEOUT: Duration = Duration::from_secs(60);
const SERVER_NAME: &str = "nearby.shichigatsu.invalid";

enum Command {
    Select(String),
    Confirm,
    Message(String),
}

pub struct NearbySession {
    commands: SyncSender<Command>,
    events: Mutex<Receiver<Vec<u8>>>,
    stop: Arc<AtomicBool>,
    closed: AtomicBool,
}

impl Drop for NearbySession {
    fn drop(&mut self) {
        self.stop.store(true, Ordering::Release);
    }
}

struct Identity {
    id: String,
    name: String,
    announcement: Value,
    certificate: CertificateDer<'static>,
    key: PrivatePkcs8KeyDer<'static>,
}

#[derive(Clone)]
struct Peer {
    name: String,
    address: SocketAddr,
    certificate: CertificateDer<'static>,
    seen: Instant,
    acknowledged: bool,
    last_reply: Option<Instant>,
}

enum Phase {
    Handshake(Instant),
    Matching {
        since: Instant,
        local_confirmed: bool,
        remote_confirmed: bool,
    },
    Connected,
}

struct Link {
    socket: TcpStream,
    tls: Connection,
    phase: Phase,
    offer: bool,
    candidates: Vec<Peer>,
    incoming: Vec<u8>,
    outgoing: VecDeque<Vec<u8>>,
    written: usize,
}

fn emit(events: &SyncSender<Vec<u8>>, value: Value) -> Result<(), &'static str> {
    events
        .try_send(value.to_string().into_bytes())
        .map_err(|_| "The nearby device event queue is full.")
}

fn local_address(address: IpAddr) -> bool {
    matches!(address, IpAddr::V4(ip) if ip.is_private() || ip.is_loopback() || ip.is_link_local())
}

fn platform() -> &'static str {
    if cfg!(target_os = "windows") {
        "Windows"
    } else if cfg!(target_os = "macos") {
        "macOS"
    } else if cfg!(target_os = "linux") {
        "Linux"
    } else {
        "Device"
    }
}

impl Identity {
    fn new(port: u16) -> Result<Self, &'static str> {
        let mut random = [0; 16];
        getrandom::fill(&mut random).map_err(|_| "Could not create a nearby session.")?;
        let id = random.iter().map(|byte| format!("{byte:02x}")).collect::<String>();
        let name = format!("{} · {}", platform(), &id[..8]);
        let certified = rcgen::generate_simple_self_signed(vec![SERVER_NAME.to_owned()])
            .map_err(|_| "Could not create a nearby certificate.")?;
        let certificate = certified.cert.der().clone();
        let key = PrivatePkcs8KeyDer::from(certified.key_pair.serialize_der());
        let announcement = json!({
            "protocol": "shichigatsu-nearby-1", "id": id, "platform": platform(),
            "port": port, "certificate": BASE64.encode(certificate.as_ref())
        });
        Ok(Self {
            id,
            name,
            announcement,
            certificate,
            key,
        })
    }
}

fn discovery_socket() -> Result<UdpSocket, &'static str> {
    let socket = Socket::new(Domain::IPV4, Type::DGRAM, Some(Protocol::UDP))
        .map_err(|_| "Could not open local-network discovery.")?;
    socket
        .set_reuse_address(true)
        .map_err(|_| "Could not share local-network discovery.")?;
    #[cfg(unix)]
    socket
        .set_reuse_port(true)
        .map_err(|_| "Could not share local-network discovery.")?;
    socket
        .set_broadcast(true)
        .map_err(|_| "Could not enable local-network discovery.")?;
    socket
        .set_ttl_v4(1)
        .map_err(|_| "Could not limit local-network discovery.")?;
    socket
        .set_nonblocking(true)
        .map_err(|_| "Could not configure local-network discovery.")?;
    socket
        .bind(&SocketAddr::from((Ipv4Addr::UNSPECIFIED, DISCOVERY_PORT)).into())
        .map_err(|_| "The local-network discovery port is unavailable.")?;
    Ok(socket.into())
}

fn local_socket() -> Option<UdpSocket> {
    let mut ports = LOCAL_PORTS;
    ports.find_map(|port| {
        let socket = UdpSocket::bind((Ipv4Addr::LOCALHOST, port)).ok()?;
        socket.set_nonblocking(true).ok()?;
        Some(socket)
    })
}

fn receive_peers(socket: &UdpSocket, identity: &Identity, peers: &mut HashMap<String, Peer>) -> bool {
    let mut changed = false;
    let mut bytes = [0; 4096];
    for _ in 0..64 {
        let (length, source) = match socket.recv_from(&mut bytes) {
            Ok(datagram) => datagram,
            // Windows reports closed loopback UDP ports on subsequent reads.
            Err(error) if error.kind() == io::ErrorKind::ConnectionReset => continue,
            Err(_) => break,
        };
        if !local_address(source.ip())
            || length == bytes.len()
            || !(source.port() == DISCOVERY_PORT || (source.ip().is_loopback() && LOCAL_PORTS.contains(&source.port())))
        {
            continue;
        }
        let Ok(packet) = serde_json::from_slice::<Value>(&bytes[..length]) else {
            continue;
        };
        if packet["protocol"] != "shichigatsu-nearby-1" {
            continue;
        }
        let acknowledged = match packet.get("replyTo") {
            Some(value) if value.as_str() == Some(identity.id.as_str()) => true,
            Some(_) => continue,
            None => false,
        };
        let Some(id) = packet["id"].as_str() else { continue };
        if id.len() != 32 || !id.bytes().all(|byte| byte.is_ascii_hexdigit()) || id == identity.id {
            continue;
        }
        let Some(platform @ ("Windows" | "macOS" | "Linux" | "Device")) = packet["platform"].as_str() else {
            continue;
        };
        let Some(port) = packet["port"]
            .as_u64()
            .and_then(|port| u16::try_from(port).ok())
            .filter(|port| *port != 0)
        else {
            continue;
        };
        let Some(encoded) = packet["certificate"].as_str() else {
            continue;
        };
        let Ok(certificate) = BASE64.decode(encoded) else {
            continue;
        };
        if certificate.is_empty() || certificate.len() > 2048 {
            continue;
        }
        let peer = if let Some(peer) = peers.get_mut(id) {
            if peer.certificate.as_ref() != certificate || peer.address.port() != port {
                continue;
            }
            peer
        } else {
            let certificate = CertificateDer::from(certificate);
            if peers.len() >= MAX_PEERS || RootCertStore::empty().add(certificate.clone()).is_err() {
                continue;
            }
            peers.entry(id.to_owned()).or_insert(Peer {
                name: format!("{platform} · {}", &id[..8]),
                address: SocketAddr::new(source.ip(), port),
                certificate,
                seen: Instant::now(),
                acknowledged: false,
                last_reply: None,
            })
        };
        if source.ip().is_loopback() {
            peer.address.set_ip(source.ip());
        }
        if peer.address.ip() != source.ip() {
            continue;
        }
        peer.seen = Instant::now();
        // Offer a device only once it has seen this search and can recognize our TLS certificate.
        if acknowledged {
            changed |= !peer.acknowledged;
            peer.acknowledged = true;
        } else if peer
            .last_reply
            .is_none_or(|last| last.elapsed() >= Duration::from_millis(500))
        {
            let mut reply = identity.announcement.clone();
            reply["replyTo"] = json!(id);
            let _ = socket.send_to(reply.to_string().as_bytes(), source);
            peer.last_reply = Some(Instant::now());
        }
    }
    changed
}

impl Link {
    fn new(socket: TcpStream, mut tls: Connection, offer: bool, candidates: Vec<Peer>) -> Result<Self, &'static str> {
        socket
            .set_nonblocking(true)
            .map_err(|_| "Could not configure the nearby connection.")?;
        socket
            .set_nodelay(true)
            .map_err(|_| "Could not configure the nearby connection.")?;
        socket
            .set_ttl(1)
            .map_err(|_| "Could not limit the nearby connection to this network.")?;
        tls.set_buffer_limit(Some(MAX_FRAME * 2));
        Ok(Self {
            socket,
            tls,
            offer,
            candidates,
            phase: Phase::Handshake(Instant::now()),
            incoming: Vec::new(),
            outgoing: VecDeque::new(),
            written: 0,
        })
    }

    fn connect(identity: &Identity, peer: Peer) -> Result<Self, &'static str> {
        let mut roots = RootCertStore::empty();
        roots
            .add(peer.certificate.clone())
            .map_err(|_| "The nearby certificate is invalid.")?;
        let provider = Arc::new(rustls::crypto::ring::default_provider());
        let mut config = ClientConfig::builder_with_provider(provider)
            .with_protocol_versions(&[&rustls::version::TLS13])
            .map_err(|_| "Could not configure nearby encryption.")?
            .with_root_certificates(roots)
            .with_client_auth_cert(vec![identity.certificate.clone()], identity.key.clone_key().into())
            .map_err(|_| "Could not configure nearby encryption.")?;
        config.enable_early_data = false;
        config.resumption = rustls::client::Resumption::disabled();
        config.alpn_protocols = vec![b"shichigatsu-nearby-1".to_vec()];
        let name = ServerName::try_from(SERVER_NAME).map_err(|_| "Could not configure nearby encryption.")?;
        let tls = ClientConnection::new(Arc::new(config), name).map_err(|_| "Could not start nearby encryption.")?;
        let socket = Socket::new(Domain::IPV4, Type::STREAM, Some(Protocol::TCP))
            .map_err(|_| "Could not open the nearby connection.")?;
        socket
            .set_ttl_v4(1)
            .map_err(|_| "Could not limit the nearby connection to this network.")?;
        socket
            .connect_timeout(&peer.address.into(), Duration::from_millis(500))
            .map_err(|_| "Could not reach the nearby device. Search again.")?;
        Self::new(socket.into(), Connection::Client(tls), true, vec![peer])
    }

    fn accept(identity: &Identity, socket: TcpStream, candidates: Vec<Peer>) -> Result<Self, &'static str> {
        let mut roots = RootCertStore::empty();
        for peer in &candidates {
            roots
                .add(peer.certificate.clone())
                .map_err(|_| "The nearby certificate is invalid.")?;
        }
        let provider = Arc::new(rustls::crypto::ring::default_provider());
        let verifier = rustls::server::WebPkiClientVerifier::builder_with_provider(Arc::new(roots), provider.clone())
            .build()
            .map_err(|_| "Could not configure nearby encryption.")?;
        let mut config = ServerConfig::builder_with_provider(provider)
            .with_protocol_versions(&[&rustls::version::TLS13])
            .map_err(|_| "Could not configure nearby encryption.")?
            .with_client_cert_verifier(verifier)
            .with_single_cert(vec![identity.certificate.clone()], identity.key.clone_key().into())
            .map_err(|_| "Could not configure nearby encryption.")?;
        config.alpn_protocols = vec![b"shichigatsu-nearby-1".to_vec()];
        config.send_tls13_tickets = 0;
        let tls = ServerConnection::new(Arc::new(config)).map_err(|_| "Could not start nearby encryption.")?;
        Self::new(socket, Connection::Server(tls), false, candidates)
    }

    fn queue(&mut self, value: Value) -> Result<(), &'static str> {
        if self.outgoing.len() >= 16 {
            return Err("The nearby device is not receiving messages.");
        }
        let message = value.to_string().into_bytes();
        if message.len() > MAX_FRAME {
            return Err("The nearby message is too large.");
        }
        let mut frame = (message.len() as u32).to_be_bytes().to_vec();
        frame.extend_from_slice(&message);
        self.outgoing.push_back(frame);
        Ok(())
    }

    fn become_connected(&mut self, events: &SyncSender<Vec<u8>>) -> Result<(), &'static str> {
        if matches!(
            self.phase,
            Phase::Matching {
                local_confirmed: true,
                remote_confirmed: true,
                ..
            }
        ) {
            self.phase = Phase::Connected;
            emit(
                events,
                json!({ "type": "connected", "role": if self.offer { "offer" } else { "answer" } }),
            )?;
        }
        Ok(())
    }

    fn command(&mut self, command: Command, events: &SyncSender<Vec<u8>>) -> Result<(), &'static str> {
        match command {
            Command::Confirm => {
                let Phase::Matching { local_confirmed, .. } = &mut self.phase else {
                    return Err("A nearby match is not awaiting confirmation.");
                };
                if !*local_confirmed {
                    *local_confirmed = true;
                    self.queue(json!({ "type": "confirm" }))?;
                }
                self.become_connected(events)
            }
            Command::Message(data) if matches!(self.phase, Phase::Connected) => {
                self.queue(json!({ "type": "message", "data": data }))
            }
            _ => Err("Confirm the matching code on both devices first."),
        }
    }

    fn frame(&mut self, message: Value, events: &SyncSender<Vec<u8>>) -> Result<(), &'static str> {
        match message["type"].as_str() {
            Some("confirm") => {
                let Phase::Matching { remote_confirmed, .. } = &mut self.phase else {
                    return Err("The nearby device sent an unexpected confirmation.");
                };
                if *remote_confirmed {
                    return Err("The nearby device sent a duplicate confirmation.");
                }
                *remote_confirmed = true;
                self.become_connected(events)
            }
            Some("message") if matches!(self.phase, Phase::Connected) => {
                let data = message["data"]
                    .as_str()
                    .filter(|data| data.len() <= MAX_MESSAGE)
                    .ok_or("The nearby message is invalid.")?;
                emit(events, json!({ "type": "message", "data": data }))
            }
            _ => Err("The nearby device sent a message before confirmation or an invalid message."),
        }
    }

    fn tick(&mut self, events: &SyncSender<Vec<u8>>) -> Result<(), &'static str> {
        match self.phase {
            Phase::Handshake(since) if since.elapsed() >= HANDSHAKE_TIMEOUT => {
                return Err("The encrypted connection timed out.");
            }
            Phase::Matching { since, .. } if since.elapsed() >= MATCH_TIMEOUT => {
                return Err("Matching-code confirmation timed out.");
            }
            _ => {}
        }
        for _ in 0..8 {
            match self.tls.read_tls(&mut self.socket) {
                Ok(0) => return Err("The nearby device disconnected."),
                Ok(_) => {
                    let state = self
                        .tls
                        .process_new_packets()
                        .map_err(|_| "Could not verify the nearby encrypted connection.")?;
                    if state.peer_has_closed() {
                        return Err("The nearby device disconnected.");
                    }
                }
                Err(error) if error.kind() == io::ErrorKind::WouldBlock => break,
                Err(_) => return Err("The nearby device disconnected."),
            }
            if !self.tls.wants_read() {
                break;
            }
        }
        if matches!(self.phase, Phase::Handshake(_)) && !self.tls.is_handshaking() {
            if self.tls.alpn_protocol() != Some(b"shichigatsu-nearby-1".as_slice()) {
                return Err("The nearby device uses an incompatible protocol.");
            }
            let certificate = self
                .tls
                .peer_certificates()
                .and_then(|certificates| certificates.first())
                .ok_or("The nearby device did not provide a certificate.")?;
            let peer = self
                .candidates
                .iter()
                .find(|peer| &peer.certificate == certificate)
                .ok_or("The nearby device is no longer recognized.")?;
            let material = self
                .tls
                .export_keying_material([0u8; 8], b"EXPORTER-Shichigatsu-Nearby-Code-v1", None)
                .map_err(|_| "Could not create the matching code.")?;
            let code = format!("{:06}", u64::from_be_bytes(material) % 1_000_000);
            emit(events, json!({ "type": "match", "name": peer.name, "code": code }))?;
            self.phase = Phase::Matching {
                since: Instant::now(),
                local_confirmed: false,
                remote_confirmed: false,
            };
        }
        let mut plaintext = [0; 8192];
        for _ in 0..16 {
            match self.tls.reader().read(&mut plaintext) {
                Ok(0) => break,
                Ok(length) => self.incoming.extend_from_slice(&plaintext[..length]),
                Err(error) if error.kind() == io::ErrorKind::WouldBlock => break,
                Err(_) => return Err("The nearby encrypted message is invalid."),
            }
            while self.incoming.len() >= 4 {
                let length = u32::from_be_bytes(self.incoming[..4].try_into().expect("four-byte prefix")) as usize;
                if length == 0 || length > MAX_FRAME {
                    return Err("The nearby message is too large or invalid.");
                }
                if self.incoming.len() < length + 4 {
                    break;
                }
                let value = serde_json::from_slice(&self.incoming[4..length + 4])
                    .map_err(|_| "The nearby message is invalid.")?;
                self.incoming.drain(..length + 4);
                self.frame(value, events)?;
            }
        }
        for _ in 0..16 {
            let Some(frame) = self.outgoing.front() else { break };
            match self.tls.writer().write(&frame[self.written..]) {
                Ok(0) => break,
                Ok(length) => self.written += length,
                Err(error) if error.kind() == io::ErrorKind::WouldBlock => break,
                Err(_) => return Err("Could not send to the nearby device."),
            }
            if self.written == frame.len() {
                self.outgoing.pop_front();
                self.written = 0;
            }
        }
        for _ in 0..16 {
            if !self.tls.wants_write() {
                break;
            }
            match self.tls.write_tls(&mut self.socket) {
                Ok(0) => return Err("The nearby device disconnected."),
                Ok(_) => {}
                Err(error) if error.kind() == io::ErrorKind::WouldBlock => break,
                Err(_) => return Err("Could not send to the nearby device."),
            }
        }
        Ok(())
    }
}

fn run(commands: &Receiver<Command>, events: &SyncSender<Vec<u8>>, stop: &AtomicBool) -> Result<(), &'static str> {
    let listener = TcpListener::bind((Ipv4Addr::UNSPECIFIED, 0)).map_err(|_| "Could not listen for nearby devices.")?;
    listener
        .set_nonblocking(true)
        .map_err(|_| "Could not configure the nearby listener.")?;
    listener
        .set_ttl(1)
        .map_err(|_| "Could not limit the nearby listener to this network.")?;
    let port = listener
        .local_addr()
        .map_err(|_| "Could not read the nearby port.")?
        .port();
    let identity = Identity::new(port)?;
    let announcement = identity.announcement.to_string();
    let discovery = discovery_socket()?;
    let local = local_socket();
    let mut peers = HashMap::new();
    let mut link: Option<Link> = None;
    let started = Instant::now();
    let mut announce_at = started;
    emit(
        events,
        json!({ "type": "devices", "name": identity.name, "devices": [] }),
    )?;
    while !stop.load(Ordering::Acquire) {
        if link.is_none() {
            if started.elapsed() >= SCAN_TIMEOUT {
                return Err("Nearby device search timed out. Search again.");
            }
            if Instant::now() >= announce_at {
                let _ = discovery.send_to(announcement.as_bytes(), (Ipv4Addr::BROADCAST, DISCOVERY_PORT));
                if let Some(local) = &local {
                    for port in LOCAL_PORTS {
                        let _ = local.send_to(announcement.as_bytes(), (Ipv4Addr::LOCALHOST, port));
                    }
                }
                announce_at = Instant::now() + Duration::from_millis(750);
            }
            let before = peers.len();
            peers.retain(|_, peer: &mut Peer| peer.seen.elapsed() < PEER_TTL);
            let mut changed = before != peers.len();
            changed |= receive_peers(&discovery, &identity, &mut peers);
            if let Some(local) = &local {
                changed |= receive_peers(local, &identity, &mut peers);
            }
            if changed {
                let mut devices: Vec<_> = peers
                    .iter()
                    .filter(|(_, peer)| peer.acknowledged)
                    .map(|(id, peer)| json!({ "id": id, "name": peer.name }))
                    .collect();
                devices.sort_by(|a, b| a["id"].as_str().cmp(&b["id"].as_str()));
                emit(
                    events,
                    json!({ "type": "devices", "name": identity.name, "devices": devices }),
                )?;
            }
        }
        for _ in 0..16 {
            let command = match commands.try_recv() {
                Ok(command) => command,
                Err(TryRecvError::Empty) => break,
                Err(TryRecvError::Disconnected) => return Ok(()),
            };
            if let Some(link) = &mut link {
                link.command(command, events)?;
            } else if let Command::Select(id) = command {
                let peer = peers
                    .get(&id)
                    .filter(|peer| peer.acknowledged && peer.seen.elapsed() < PEER_TTL)
                    .ok_or("The selected device is no longer nearby. Search again.")?;
                link = Some(Link::connect(&identity, peer.clone())?);
            } else {
                return Err("Select a nearby device first.");
            }
        }
        if link.is_none() {
            for _ in 0..8 {
                match listener.accept() {
                    Ok((socket, address)) => {
                        if !local_address(address.ip()) {
                            continue;
                        }
                        let candidates: Vec<_> = peers
                            .values()
                            .filter(|peer| peer.address.ip() == address.ip() && peer.seen.elapsed() < PEER_TTL)
                            .cloned()
                            .collect();
                        if candidates.is_empty() {
                            continue;
                        }
                        link = Some(Link::accept(&identity, socket, candidates)?);
                        break;
                    }
                    Err(error) if error.kind() == io::ErrorKind::WouldBlock => break,
                    Err(_) => return Err("Could not accept the nearby connection."),
                }
            }
        }
        if let Some(link) = &mut link {
            link.tick(events)?;
        }
        std::thread::sleep(Duration::from_millis(10));
    }
    Ok(())
}

#[unsafe(no_mangle)]
pub extern "C" fn nearby_start() -> *mut NearbySession {
    let (commands, command_receiver) = mpsc::sync_channel(16);
    let (events, event_receiver) = mpsc::sync_channel(32);
    let stop = Arc::new(AtomicBool::new(false));
    let worker_stop = stop.clone();
    if std::thread::Builder::new()
        .name("nearby-sync".to_owned())
        .spawn(move || {
            if let Err(reason) = run(&command_receiver, &events, &worker_stop) {
                let _ = emit(&events, json!({ "type": "closed", "reason": reason }));
            }
        })
        .is_err()
    {
        return std::ptr::null_mut();
    }
    Box::into_raw(Box::new(NearbySession {
        commands,
        events: Mutex::new(event_receiver),
        stop,
        closed: AtomicBool::new(false),
    }))
}

/// # Safety
/// The session must be live and command must reference readable bytes for this call.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nearby_send(session: *mut NearbySession, command: FfiBytes) -> bool {
    if session.is_null() || command.length > MAX_FRAME || (command.length != 0 && command.data.is_null()) {
        return false;
    }
    let Ok(value) = serde_json::from_slice::<Value>(unsafe { command.as_slice() }) else {
        return false;
    };
    let command = match value["type"].as_str() {
        Some("select") => {
            let Some(id) = value["id"]
                .as_str()
                .filter(|id| id.len() == 32 && id.bytes().all(|byte| byte.is_ascii_hexdigit()))
            else {
                return false;
            };
            Command::Select(id.to_owned())
        }
        Some("confirm") => Command::Confirm,
        Some("message") => {
            let Some(data) = value["data"].as_str().filter(|data| data.len() <= MAX_MESSAGE) else {
                return false;
            };
            Command::Message(data.to_owned())
        }
        _ => return false,
    };
    unsafe { &*session }.commands.try_send(command).is_ok()
}

/// # Safety
/// The session must be live. Callback bytes are valid only during the callback.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nearby_poll(
    session: *mut NearbySession,
    context: *mut c_void,
    callback: extern "C" fn(*mut c_void, FfiBytes),
) -> bool {
    if session.is_null() {
        return false;
    }
    let session = unsafe { &*session };
    if session.closed.load(Ordering::Acquire) {
        return false;
    }
    let Ok(receiver) = session.events.lock() else {
        return false;
    };
    let event = match receiver.try_recv() {
        Ok(event) => event,
        Err(TryRecvError::Empty) => return false,
        Err(TryRecvError::Disconnected) => json!({ "type": "closed", "reason": "The nearby session ended." })
            .to_string()
            .into_bytes(),
    };
    drop(receiver);
    if serde_json::from_slice::<Value>(&event).is_ok_and(|value| value["type"] == "closed") {
        session.closed.store(true, Ordering::Release);
    }
    callback(context, FfiBytes::from_slice(&event));
    true
}

/// # Safety
/// The session must be null or a live pointer returned by nearby_start, freed once.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn nearby_free(session: *mut NearbySession) {
    if !session.is_null() {
        drop(unsafe { Box::from_raw(session) });
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    struct Session(*mut NearbySession);

    impl Session {
        fn new() -> Self {
            let session = nearby_start();
            assert!(!session.is_null());
            Self(session)
        }

        fn send(&self, command: Value) -> bool {
            let bytes = command.to_string();
            unsafe { nearby_send(self.0, FfiBytes::from_slice(bytes.as_bytes())) }
        }

        fn event(&self) -> Option<Value> {
            extern "C" fn receive(context: *mut c_void, bytes: FfiBytes) {
                let event = unsafe { &mut *context.cast::<Option<Value>>() };
                *event = Some(serde_json::from_slice(unsafe { bytes.as_slice() }).unwrap());
            }
            let mut event = None;
            unsafe { nearby_poll(self.0, (&raw mut event).cast(), receive) };
            event
        }

        fn wait(&self, kind: &str) -> Value {
            let deadline = Instant::now() + Duration::from_secs(10);
            loop {
                if let Some(event) = self.event() {
                    if event["type"] == kind {
                        return event;
                    }
                    assert_ne!(event["type"], "closed", "{event}");
                }
                assert!(Instant::now() < deadline, "Timed out waiting for {kind}");
                std::thread::sleep(Duration::from_millis(10));
            }
        }
    }

    impl Drop for Session {
        fn drop(&mut self) {
            unsafe { nearby_free(self.0) };
        }
    }

    fn matching_sessions() -> (Session, Session) {
        let first = Session::new();
        let second = Session::new();
        let first_name = first.wait("devices")["name"].as_str().unwrap().to_owned();
        let second_name = second.wait("devices")["name"].as_str().unwrap().to_owned();
        assert_ne!(first_name, second_name);
        let peer_id = loop {
            let event = first.wait("devices");
            if let Some(peer) = event["devices"]
                .as_array()
                .unwrap()
                .iter()
                .find(|peer| peer["name"] == second_name)
            {
                break peer["id"].as_str().unwrap().to_owned();
            }
        };
        loop {
            let event = second.wait("devices");
            if event["devices"]
                .as_array()
                .unwrap()
                .iter()
                .any(|peer| peer["name"] == first_name)
            {
                break;
            }
        }
        assert!(!first.send(json!({ "type": "select", "id": "127.0.0.1:80" })));
        assert!(first.send(json!({ "type": "select", "id": peer_id })));
        let first_match = first.wait("match");
        let second_match = second.wait("match");
        assert_eq!(first_match["name"], second_name);
        assert_eq!(second_match["name"], first_name);
        let code = first_match["code"].as_str().unwrap();
        assert_eq!(code.len(), 6);
        assert!(code.bytes().all(|byte| byte.is_ascii_digit()));
        assert_eq!(first_match["code"], second_match["code"]);
        (first, second)
    }

    #[test]
    fn discovers_pairs_and_requires_both_confirmations_before_messages() {
        let (first, second) = matching_sessions();
        assert!(first.send(json!({ "type": "confirm" })));
        std::thread::sleep(Duration::from_millis(150));
        assert!(first.event().is_none());
        assert!(second.event().is_none());
        assert!(second.send(json!({ "type": "confirm" })));
        assert_eq!(first.wait("connected")["role"], "offer");
        assert_eq!(second.wait("connected")["role"], "answer");
        let payload = "\u{0}\n🗓".repeat(1000);
        assert!(first.send(json!({ "type": "message", "data": payload })));
        assert_eq!(second.wait("message")["data"], payload);
        assert!(second.send(json!({ "type": "message", "data": "reply" })));
        assert_eq!(first.wait("message")["data"], "reply");
        assert!(!first.send(json!({ "type": "message", "data": "x".repeat(MAX_MESSAGE + 1) })));
        drop(first);
        second.wait("closed");
    }

    #[test]
    fn closes_without_delivering_a_message_before_both_confirmations() {
        let (first, second) = matching_sessions();
        assert!(first.send(json!({ "type": "confirm" })));
        assert!(first.send(json!({ "type": "message", "data": "must not arrive" })));
        assert_eq!(
            first.wait("closed")["reason"],
            "Confirm the matching code on both devices first."
        );
        assert_eq!(second.wait("closed")["reason"], "The nearby device disconnected.");
    }
}

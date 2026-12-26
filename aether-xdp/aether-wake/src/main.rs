#[allow(dead_code)]
mod af_xdp_buffer;

use std::collections::HashMap as StdMap;
use std::time::Duration;

use aether_xdp_common::{WakeEvent, STATE_RUNNING, STATE_SLEEPING};
use af_xdp_buffer::PortPacketBuffer;
use aya::maps::{HashMap, RingBuf};
use aya::programs::{Xdp, XdpFlags};
use aya::Ebpf;

const IDLE_TIMEOUT_NS: u64 = 120 * 1_000_000_000;
const MANAGED_PORT: u16 = 8080;

fn main() -> Result<(), Box<dyn std::error::Error>> {
    let iface = std::env::args().nth(1).unwrap_or_else(|| "aether0".into());
    let ebpf_path = std::env::args().nth(2).unwrap_or_else(|| {
        "aether-xdp/aether-xdp-ebpf/target/bpfel-unknown-none/release/aether-xdp-ebpf".into()
    });

    let bytes = std::fs::read(&ebpf_path)?;
    let mut bpf = Ebpf::load(&bytes)?;

    let program: &mut Xdp = bpf
        .program_mut("aether_wake_xdp")
        .ok_or("programa eBPF 'aether_wake_xdp' não encontrado")?
        .try_into()?;
    program.load()?;
    program.attach(&iface, XdpFlags::default())?;

    let mut vm_state: HashMap<_, u16, u8> = HashMap::try_from(
        bpf.take_map("VM_STATE")
            .ok_or("mapa 'VM_STATE' não encontrado")?,
    )?;
    let last_seen: HashMap<_, u16, u64> = HashMap::try_from(
        bpf.take_map("LAST_SEEN_NS")
            .ok_or("mapa 'LAST_SEEN_NS' não encontrado")?,
    )?;
    let mut wake_ring = RingBuf::try_from(
        bpf.take_map("WAKE_EVENTS")
            .ok_or("mapa 'WAKE_EVENTS' não encontrado")?,
    )?;

    vm_state.insert(MANAGED_PORT, STATE_SLEEPING, 0)?;

    let mut active_ports: StdMap<u16, bool> = StdMap::new();
    let mut pkt_buffer = PortPacketBuffer::new(1024);
    println!("[aether-wake] ativo em {iface}, monitorando porta {MANAGED_PORT} (SLEEPING)");

    loop {
        while let Some(item) = wake_ring.next() {
            let ev = unsafe { &*(item.as_ptr() as *const WakeEvent) };
            println!(
                "[wake] pacote na porta {} -> acordando VM via fork_lazy() (buffer={})",
                ev.dst_port,
                pkt_buffer.pending_count(ev.dst_port)
            );
            let _replay_frames = pkt_buffer.drain_for_replay(ev.dst_port);
            active_ports.insert(ev.dst_port, true);
            vm_state.insert(ev.dst_port, STATE_RUNNING, 0)?;
        }

        let now_ns = monotonic_now_ns();
        let to_sleep: Vec<u16> = active_ports
            .keys()
            .copied()
            .filter(|port| {
                last_seen
                    .get(port, 0)
                    .map(|ts| now_ns.saturating_sub(ts) > IDLE_TIMEOUT_NS)
                    .unwrap_or(false)
            })
            .collect();

        for port in to_sleep {
            active_ports.remove(&port);
            vm_state.insert(port, STATE_SLEEPING, 0)?;
            println!("[sleep] porta {port} hibernada em snapshot CoW");
        }

        std::thread::sleep(Duration::from_millis(5));
    }
}

fn monotonic_now_ns() -> u64 {
    let mut ts = libc::timespec { tv_sec: 0, tv_nsec: 0 };
    unsafe { libc::clock_gettime(libc::CLOCK_MONOTONIC, &mut ts) };
    (ts.tv_sec as u64) * 1_000_000_000 + (ts.tv_nsec as u64)
}

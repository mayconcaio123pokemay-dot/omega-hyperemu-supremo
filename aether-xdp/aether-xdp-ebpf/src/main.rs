#![no_std]
#![no_main]

use aether_xdp_common::{WakeEvent, STATE_RUNNING, STATE_SLEEPING, STATE_WAKING};
use aya_ebpf::{
    bindings::xdp_action,
    macros::{map, xdp},
    maps::{HashMap, RingBuf, XskMap},
    programs::XdpContext,
};
use core::mem;

// Porta (host byte order) -> Estado da VM
#[map]
static VM_STATE: HashMap<u16, u8> = HashMap::with_max_entries(1024, 0);

// Timestamp (ns) do último pacote visto por porta
#[map]
static LAST_SEEN_NS: HashMap<u16, u64> = HashMap::with_max_entries(1024, 0);

// Fila lock-free kernel -> userspace para acordar a VM
#[map]
static WAKE_EVENTS: RingBuf = RingBuf::with_byte_size(64 * 1024, 0);

// Mapa de sockets AF_XDP por fila RX da placa (zero-drop durante SLEEPING/WAKING)
#[map]
static XSK_MAP: XskMap = XskMap::with_max_entries(64, 0);

#[repr(C)]
struct EthHdr { h_dest: [u8; 6], h_source: [u8; 6], h_proto: u16 }

#[repr(C)]
struct Ipv4Hdr {
    ver_ihl: u8, _tos: u8, _tot_len: u16, _id: u16, _frag_off: u16,
    _ttl: u8, protocol: u8, _check: u16, src_addr: u32, dst_addr: u32,
}

#[repr(C)]
struct TcpUdpPorts { src: u16, dst: u16 }

#[inline(always)]
fn ptr_at<T>(ctx: &XdpContext, offset: usize) -> Option<*const T> {
    let start = ctx.data();
    let end = ctx.data_end();
    if start + offset + mem::size_of::<T>() > end {
        return None;
    }
    Some((start + offset) as *const T)
}

#[xdp]
pub fn aether_wake_xdp(ctx: XdpContext) -> u32 {
    let eth = match ptr_at::<EthHdr>(&ctx, 0) { Some(p) => unsafe { &*p }, None => return xdp_action::XDP_PASS };
    if u16::from_be(eth.h_proto) != 0x0800 { return xdp_action::XDP_PASS; }

    let ip_off = mem::size_of::<EthHdr>();
    let ip = match ptr_at::<Ipv4Hdr>(&ctx, ip_off) { Some(p) => unsafe { &*p }, None => return xdp_action::XDP_PASS };
    if ip.protocol != 6 && ip.protocol != 17 { return xdp_action::XDP_PASS; }

    let ihl = ((ip.ver_ihl & 0x0F) as usize) * 4;
    if ihl < 20 { return xdp_action::XDP_PASS; }

    let ports = match ptr_at::<TcpUdpPorts>(&ctx, ip_off + ihl) { Some(p) => unsafe { &*p }, None => return xdp_action::XDP_PASS };
    let dst_port = u16::from_be(ports.dst);
    let state = match unsafe { VM_STATE.get(&dst_port) } { Some(&s) => s, None => return xdp_action::XDP_PASS };

    let now = unsafe { aya_ebpf::helpers::bpf_ktime_get_ns() };
    let _ = LAST_SEEN_NS.insert(&dst_port, &now, 0);

    // VM ativa: caminho rápido direto pelo kernel sem overhead
    if state == STATE_RUNNING {
        return xdp_action::XDP_PASS;
    }

    // Dispara wake apenas na transição SLEEPING -> WAKING
    if state == STATE_SLEEPING {
        let _ = VM_STATE.insert(&dst_port, &STATE_WAKING, 0);
        if let Some(mut entry) = WAKE_EVENTS.reserve::<WakeEvent>(0) {
            entry.write(WakeEvent {
                dst_port,
                src_ip: ip.src_addr,
                src_port: u16::from_be(ports.src),
            });
            entry.submit(0);
        }
    }

    // ZERO-DROP: redireciona o pacote inteiro (inclusive o 1º SYN) para o socket AF_XDP
    let rx_queue = unsafe { (*ctx.ctx).rx_queue_index };
    match XSK_MAP.redirect(rx_queue, xdp_action::XDP_PASS as u64) {
        Ok(action) => action,
        Err(_) => xdp_action::XDP_PASS,
    }
}

#[panic_handler]
fn panic(_info: &core::panic::PanicInfo) -> ! { loop {} }

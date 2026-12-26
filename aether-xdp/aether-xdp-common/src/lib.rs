#![no_std]
pub const STATE_SLEEPING: u8 = 0;
pub const STATE_WAKING: u8 = 1;
pub const STATE_RUNNING: u8 = 2;
#[repr(C)]
#[derive(Copy, Clone)]
pub struct WakeEvent { pub dst_port: u16, pub src_ip: u32, pub src_port: u16 }

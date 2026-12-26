use std::sync::atomic::{fence, Ordering};
use crate::virtio_blk_uring::{BlkDescChain, VirtioBlkReqHdr};

const VRING_DESC_F_NEXT: u16 = 1;

#[repr(C)]
#[derive(Copy, Clone)]
pub struct VringDesc { pub addr: u64, pub len: u32, pub flags: u16, pub next: u16 }

#[repr(C)]
#[derive(Copy, Clone)]
pub struct VringUsedElem { pub id: u32, pub len: u32 }

pub struct SplitVirtqueue {
    size: u16,
    desc_table_gpa: u64,
    avail_ring_gpa: u64,
    used_ring_gpa: u64,
    last_avail_idx: u16,
    used_idx: u16,
}

impl SplitVirtqueue {
    pub fn new(size: u16, desc_table_gpa: u64, avail_ring_gpa: u64, used_ring_gpa: u64) -> Self {
        assert!(size.is_power_of_two(), "Virtqueue size precisa ser potência de 2");
        Self { size, desc_table_gpa, avail_ring_gpa, used_ring_gpa, last_avail_idx: 0, used_idx: 0 }
    }

    #[inline]
    unsafe fn ptr_at<T>(&self, guest_mem: *mut u8, guest_len: usize, gpa: u64) -> Option<*mut T> {
        let off = gpa as usize;
        if off.checked_add(std::mem::size_of::<T>())? > guest_len { return None; }
        Some(guest_mem.add(off) as *mut T)
    }

    pub unsafe fn pop_blk_chain(&mut self, guest_mem: *mut u8, guest_len: usize) -> Option<BlkDescChain> {
        let avail_idx = self.ptr_at::<u16>(guest_mem, guest_len, self.avail_ring_gpa + 2)?.read_volatile();
        if avail_idx == self.last_avail_idx { return None; }
        fence(Ordering::Acquire);
        let slot = (self.last_avail_idx % self.size) as u64;
        let head_idx = self.ptr_at::<u16>(guest_mem, guest_len, self.avail_ring_gpa + 4 + slot * 2)?.read_volatile();
        self.last_avail_idx = self.last_avail_idx.wrapping_add(1);
        let d0 = self.read_desc(guest_mem, guest_len, head_idx)?;
        if d0.flags & VRING_DESC_F_NEXT == 0 { return None; }
        let hdr = self.ptr_at::<VirtioBlkReqHdr>(guest_mem, guest_len, d0.addr)?.read_volatile();
        let d1 = self.read_desc(guest_mem, guest_len, d0.next)?;
        if d1.flags & VRING_DESC_F_NEXT == 0 { return None; }
        let d2 = self.read_desc(guest_mem, guest_len, d1.next)?;
        Some(BlkDescChain { head_idx, hdr, data_gpa: d1.addr, data_len: d1.len, status_gpa: d2.addr })
    }

    pub unsafe fn push_used(&mut self, guest_mem: *mut u8, guest_len: usize, head_desc_idx: u16, bytes_written: u32) {
        let slot = (self.used_idx % self.size) as u64;
        let elem_gpa = self.used_ring_gpa + 4 + slot * std::mem::size_of::<VringUsedElem>() as u64;
        if let Some(elem_ptr) = self.ptr_at::<VringUsedElem>(guest_mem, guest_len, elem_gpa) {
            elem_ptr.write_volatile(VringUsedElem { id: head_desc_idx as u32, len: bytes_written });
        }
        fence(Ordering::Release);
        self.used_idx = self.used_idx.wrapping_add(1);
        if let Some(idx_ptr) = self.ptr_at::<u16>(guest_mem, guest_len, self.used_ring_gpa + 2) {
            idx_ptr.write_volatile(self.used_idx);
        }
    }

    unsafe fn read_desc(&self, guest_mem: *mut u8, guest_len: usize, idx: u16) -> Option<VringDesc> {
        if idx >= self.size { return None; }
        let gpa = self.desc_table_gpa + (idx as u64) * std::mem::size_of::<VringDesc>() as u64;
        Some(self.ptr_at::<VringDesc>(guest_mem, guest_len, gpa)?.read_volatile())
    }
}

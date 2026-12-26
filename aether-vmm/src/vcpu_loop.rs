use kvm_ioctls::VcpuExit;
use crate::virtio_blk_uring::VirtioBlkUring;
use crate::virtqueue::SplitVirtqueue;
use crate::vm::MicroVm;

const VIRTIO_BLK_MMIO_NOTIFY: u64 = 0xD000_0050;

pub fn run_vcpu_loop(vm: &mut MicroVm, vq: &mut SplitVirtqueue, blk: &mut VirtioBlkUring) -> Result<(), String> {
    let mem_ptr = vm.guest_mem_ptr();
    let mem_len = vm.guest_mem_len();
    loop {
        match vm.run_once()? {
            VcpuExit::MmioWrite(addr, _data) if addr == VIRTIO_BLK_MMIO_NOTIFY => {
                let mut queued = 0usize;
                while let Some(chain) = unsafe { vq.pop_blk_chain(mem_ptr, mem_len) } {
                    if let Some((head, len)) = blk.enqueue(chain)? {
                        unsafe { vq.push_used(mem_ptr, mem_len, head, len) };
                    } else { queued += 1; }
                }
                if queued > 0 { blk.submit_batch()?; }
            }
            VcpuExit::IoOut(port, data) if port == 0x3F8 => {
                if let Some(&byte) = data.first() { print!("{}", byte as char); }
            }
            VcpuExit::Hlt | VcpuExit::Shutdown => {
                for (head, len) in blk.drain_completions() {
                    unsafe { vq.push_used(mem_ptr, mem_len, head, len) };
                }
                break;
            }
            _ => {}
        }
        for (head, len) in blk.drain_completions() {
            unsafe { vq.push_used(mem_ptr, mem_len, head, len) };
        }
    }
    Ok(())
}

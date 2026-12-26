use std::ptr;
use std::sync::Arc;

use kvm_bindings::{kvm_userspace_memory_region, KVM_MEM_LOG_DIRTY_PAGES};
use kvm_ioctls::{Kvm, VcpuFd, VmFd};

use crate::cow_mem::{Snapshot, VcpuState, PAGE_SIZE};
use crate::uffd_pager::UffdPager;

pub struct MicroVm {
    vm: VmFd,
    vcpu: VcpuFd,
    guest_mem_ptr: *mut u8,
    guest_mem_len: usize,
    next_snap_id: u64,
    _pager: Option<UffdPager>,
}

impl MicroVm {
    pub fn new(mem_size_bytes: usize) -> Result<Self, String> {
        assert_eq!(mem_size_bytes % PAGE_SIZE, 0, "RAM precisa ser múltiplo de 4 KiB");
        let kvm = Kvm::new().map_err(|e| format!("Falha ao abrir /dev/kvm: {e}"))?;
        let vm = kvm.create_vm().map_err(|e| format!("Falha ao criar VM: {e}"))?;
        let ptr = unsafe {
            libc::mmap(ptr::null_mut(), mem_size_bytes,
                       libc::PROT_READ | libc::PROT_WRITE,
                       libc::MAP_ANONYMOUS | libc::MAP_PRIVATE, -1, 0)
        };
        if ptr == libc::MAP_FAILED {
            return Err("mmap da memória do convidado falhou".into());
        }
        let mem_region = kvm_userspace_memory_region {
            slot: 0,
            flags: KVM_MEM_LOG_DIRTY_PAGES,
            guest_phys_addr: 0,
            memory_size: mem_size_bytes as u64,
            userspace_addr: ptr as u64,
        };
        unsafe {
            vm.set_user_memory_region(mem_region)
                .map_err(|e| format!("set_user_memory_region falhou: {e}"))?;
        }
        let vcpu = vm.create_vcpu(0).map_err(|e| format!("create_vcpu falhou: {e}"))?;
        Ok(Self { vm, vcpu, guest_mem_ptr: ptr as *mut u8,
                  guest_mem_len: mem_size_bytes, next_snap_id: 1, _pager: None })
    }

    fn mem_slice(&self) -> &[u8] {
        unsafe { std::slice::from_raw_parts(self.guest_mem_ptr, self.guest_mem_len) }
    }
    fn mem_slice_mut(&mut self) -> &mut [u8] {
        unsafe { std::slice::from_raw_parts_mut(self.guest_mem_ptr, self.guest_mem_len) }
    }
    pub fn mem_check(&self, off: usize) -> u8 { self.mem_slice()[off] }
    pub fn guest_mem_mut(&mut self) -> &mut [u8] { self.mem_slice_mut() }
    pub fn guest_mem_ptr(&self) -> *mut u8 { self.guest_mem_ptr }
    pub fn guest_mem_len(&self) -> usize { self.guest_mem_len }
    pub fn run_once(&mut self) -> Result<kvm_ioctls::VcpuExit<'_>, String> { self.vcpu.run().map_err(|e| format!("vcpu.run falhou: {e}")) }

    pub fn capture_vcpu_state(&self) -> Result<VcpuState, String> {
        Ok(VcpuState {
            regs: self.vcpu.get_regs().map_err(|e| format!("get_regs: {e}"))?,
            sregs: self.vcpu.get_sregs().map_err(|e| format!("get_sregs: {e}"))?,
        })
    }
    pub fn restore_vcpu_state(&self, state: &VcpuState) -> Result<(), String> {
        self.vcpu.set_sregs(&state.sregs).map_err(|e| format!("set_sregs: {e}"))?;
        self.vcpu.set_regs(&state.regs).map_err(|e| format!("set_regs: {e}"))?;
        Ok(())
    }

    pub fn snapshot(&mut self, parent: Option<Arc<Snapshot>>) -> Result<Arc<Snapshot>, String> {
        let vcpu = self.capture_vcpu_state()?;
        let id = self.next_snap_id;
        self.next_snap_id += 1;
        Ok(match parent {
            None => {
                let _ = self.vm.get_dirty_log(0, self.guest_mem_len);
                Snapshot::from_full_memory(id, self.mem_slice(), vcpu)
            }
            Some(parent_snap) => {
                let dirty_bitmap = self.vm.get_dirty_log(0, self.guest_mem_len)
                    .map_err(|e| format!("get_dirty_log falhou: {e}"))?;
                Snapshot::checkpoint_delta(id, parent_snap, self.mem_slice(), &dirty_bitmap, vcpu)
            }
        })
    }

    pub fn rollback_to(&mut self, snap: &Snapshot) -> Result<(), String> {
        snap.materialize_into(self.mem_slice_mut());
        self.restore_vcpu_state(&snap.vcpu)?;
        let _ = self.vm.get_dirty_log(0, self.guest_mem_len);
        Ok(())
    }

    /// Fork O(1): sem materialize_into; páginas chegam via userfaultfd.
    pub fn fork_lazy(snap: Arc<Snapshot>, mem_size_bytes: usize) -> Result<Self, String> {
        let mut child = Self::new(mem_size_bytes)?;
        let pager = UffdPager::start(child.guest_mem_ptr, child.guest_mem_len, snap.clone())?;
        child.restore_vcpu_state(&snap.vcpu)?;
        child._pager = Some(pager);
        let _ = child.vm.get_dirty_log(0, child.guest_mem_len);
        Ok(child)
    }
}

impl Drop for MicroVm {
    fn drop(&mut self) {
        unsafe { libc::munmap(self.guest_mem_ptr as *mut libc::c_void, self.guest_mem_len); }
    }
}

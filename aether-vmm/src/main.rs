mod cow_mem;
mod orchestrator;
mod uffd_pager;
mod vcpu_loop;
mod virtio_blk_uring;
mod virtqueue;
mod vm;
use std::time::Duration;
use orchestrator::{AetherOrchestrator, ServicePolicy};
fn main() -> Result<(), String> {
    // Smoke Módulo 1+2: snapshot CoW + fork_lazy + rollback
    {
        const RAM: usize = 16 * 1024 * 1024;
        let mut vm = vm::MicroVm::new(RAM)?;
        let base = vm.snapshot(None)?;
        println!("[snap #{}] raiz ({} páginas)", base.id, base.dirty_pages.len());
        vm.guest_mem_mut()[0x1000] = 0xAA;
        vm.guest_mem_mut()[0x5000] = 0xBB;
        let delta = vm.snapshot(None)?;
        assert_eq!(delta.dirty_pages.len(), 2);
        let child = vm::MicroVm::fork_lazy(delta.clone(), RAM)?;
        assert_eq!(child.mem_check(0x1000), 0xAA);
        assert_eq!(child.mem_check(0x5000), 0xBB);
        println!("[fork_lazy] páginas sob demanda OK");
        vm.rollback_to(&base)?;
        assert_eq!(vm.mem_check(0x1000), 0x00);
        println!("[rollback] base limpa OK");
    }
    // Orquestrador unificado: wake -> tick -> auto-cura -> hibernação
    let mut orch = AetherOrchestrator::new();
    orch.register(ServicePolicy {
        name: "api-prod".into(), port: 8080,
        mem_size_bytes: 64 * 1024 * 1024,
        disk_image: "/tmp/aether-api-rootfs.img".into(),
        idle_timeout: Duration::from_secs(120),
        checkpoint_interval: Duration::from_secs(60),
        max_health_failures: 3,
    })?;
    orch.on_wake_event(8080)?;
    let svc = orch.services.get_mut(&8080).unwrap();
    svc.tick(Duration::from_secs(2), true)?;
    svc.tick(Duration::from_secs(1), false)?;
    svc.tick(Duration::from_secs(1), false)?;
    svc.tick(Duration::from_secs(1), false)?;
    svc.tick(Duration::from_secs(125), true)?;
    // Smoke Módulo 5: split virtqueue sobre RAM do guest
    {
        let mut mem = vec![0u8; 65536];
        // desc table em 0x1000, avail 0x2000, used 0x3000, hdr 0x4000, data 0x5000, status 0x6000
        let put_desc = |mem: &mut [u8], idx: usize, addr: u64, len: u32, flags: u16, next: u16| {
            let o = 0x1000 + idx * 16;
            mem[o..o+8].copy_from_slice(&addr.to_le_bytes());
            mem[o+8..o+12].copy_from_slice(&len.to_le_bytes());
            mem[o+12..o+14].copy_from_slice(&flags.to_le_bytes());
            mem[o+14..o+16].copy_from_slice(&next.to_le_bytes());
        };
        put_desc(&mut mem, 0, 0x4000, 16, 1, 1);
        put_desc(&mut mem, 1, 0x5000, 512, 1, 2);
        put_desc(&mut mem, 2, 0x6000, 1, 0, 0);
        mem[0x4000..0x4004].copy_from_slice(&1u32.to_le_bytes()); // T_OUT
        mem[0x4008..0x4010].copy_from_slice(&7u64.to_le_bytes()); // sector 7
        mem[0x2002..0x2004].copy_from_slice(&1u16.to_le_bytes()); // avail.idx=1
        mem[0x2004..0x2006].copy_from_slice(&0u16.to_le_bytes()); // ring[0]=head 0
        let mut vq = virtqueue::SplitVirtqueue::new(8, 0x1000, 0x2000, 0x3000);
        let chain = unsafe { vq.pop_blk_chain(mem.as_mut_ptr(), mem.len()) }.expect("cadeia");
        assert_eq!(chain.hdr.req_type, 1); assert_eq!(chain.hdr.sector, 7);
        assert_eq!(chain.data_gpa, 0x5000); assert_eq!(chain.status_gpa, 0x6000);
        unsafe { vq.push_used(mem.as_mut_ptr(), mem.len(), chain.head_idx, 513) };
        assert_eq!(u16::from_le_bytes([mem[0x3002], mem[0x3003]]), 1);
        println!("[virtqueue] pop/push split ring OK");
    }
    println!("AETHER-VMM OK");
    Ok(())
}

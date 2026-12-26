use std::collections::HashMap;
use std::sync::Arc;
use std::time::{Duration, Instant};
use crate::cow_mem::Snapshot;
use crate::virtio_blk_uring::VirtioBlkUring;
use crate::vm::MicroVm;

#[derive(Clone, Debug)]
pub struct ServicePolicy {
    pub name: String,
    pub port: u16,
    pub mem_size_bytes: usize,
    pub disk_image: String,
    pub idle_timeout: Duration,
    pub checkpoint_interval: Duration,
    pub max_health_failures: u32,
}

pub enum ServicePhase {
    Sleeping,
    Running { vm: MicroVm, blk: VirtioBlkUring, started_at: Instant,
              last_checkpoint: Instant, consecutive_failures: u32 },
}

pub struct ManagedService {
    pub policy: ServicePolicy,
    pub last_healthy_snapshot: Arc<Snapshot>,
    pub checkpoint_ring: Vec<Arc<Snapshot>>,
    pub phase: ServicePhase,
}

impl ManagedService {
    pub fn bootstrap(policy: ServicePolicy) -> Result<Self, String> {
        let mut vm = MicroVm::new(policy.mem_size_bytes)?;
        let root_snap = vm.snapshot(None)?;
        Ok(Self { policy, last_healthy_snapshot: root_snap.clone(),
                  checkpoint_ring: vec![root_snap], phase: ServicePhase::Sleeping })
    }

    pub fn wake(&mut self) -> Result<(), String> {
        if matches!(self.phase, ServicePhase::Running { .. }) { return Ok(()); }
        let vm = MicroVm::fork_lazy(self.last_healthy_snapshot.clone(), self.policy.mem_size_bytes)?;
        let blk = VirtioBlkUring::new(&self.policy.disk_image, 256, vm.guest_mem_ptr(), self.policy.mem_size_bytes)?;
        let now = Instant::now();
        self.phase = ServicePhase::Running { vm, blk, started_at: now, last_checkpoint: now, consecutive_failures: 0 };
        println!("[{}] RUNNING via fork_lazy (snap #{})", self.policy.name, self.last_healthy_snapshot.id);
        Ok(())
    }

    pub fn checkpoint(&mut self, max_ring: usize) -> Result<(), String> {
        let ServicePhase::Running { vm, last_checkpoint, .. } = &mut self.phase else { return Ok(()); };
        let delta = vm.snapshot(Some(self.last_healthy_snapshot.clone()))?;
        println!("[{}] checkpoint CoW #{} ({} páginas)", self.policy.name, delta.id, delta.dirty_pages.len());
        self.last_healthy_snapshot = delta.clone();
        self.checkpoint_ring.push(delta);
        if self.checkpoint_ring.len() > max_ring { self.checkpoint_ring.remove(0); }
        *last_checkpoint = Instant::now();
        Ok(())
    }

    pub fn hibernate(&mut self) -> Result<(), String> {
        if matches!(self.phase, ServicePhase::Sleeping) { return Ok(()); }
        self.checkpoint(8)?;
        self.phase = ServicePhase::Sleeping;
        println!("[{}] SLEEPING (RAM liberada, snap #{})", self.policy.name, self.last_healthy_snapshot.id);
        Ok(())
    }

    pub fn heal_rollback(&mut self) -> Result<(), String> {
        println!("[{}] falha crítica -> rollback snap #{}", self.policy.name, self.last_healthy_snapshot.id);
        self.phase = ServicePhase::Sleeping;
        self.wake()
    }

    pub fn tick(&mut self, last_packet_age: Duration, is_healthy: bool) -> Result<bool, String> {
        let (mut need_sleep, mut need_heal, mut need_ckpt) = (false, false, false);
        if let ServicePhase::Running { blk, last_checkpoint, consecutive_failures, .. } = &mut self.phase {
            let _completed = blk.drain_completions();
            if is_healthy { *consecutive_failures = 0; }
            else {
                *consecutive_failures += 1;
                if *consecutive_failures >= self.policy.max_health_failures { need_heal = true; }
            }
            if last_checkpoint.elapsed() >= self.policy.checkpoint_interval { need_ckpt = true; }
            if last_packet_age >= self.policy.idle_timeout { need_sleep = true; }
        }
        if need_heal { self.heal_rollback()?; return Ok(true); }
        if need_sleep { self.hibernate()?; return Ok(false); }
        if need_ckpt { self.checkpoint(8)?; }
        Ok(matches!(self.phase, ServicePhase::Running { .. }))
    }
}

pub struct AetherOrchestrator { pub services: HashMap<u16, ManagedService> }

impl AetherOrchestrator {
    pub fn new() -> Self { Self { services: HashMap::new() } }
    pub fn register(&mut self, policy: ServicePolicy) -> Result<(), String> {
        let port = policy.port;
        self.services.insert(port, ManagedService::bootstrap(policy)?);
        Ok(())
    }
    pub fn on_wake_event(&mut self, dst_port: u16) -> Result<(), String> {
        if let Some(svc) = self.services.get_mut(&dst_port) { svc.wake()?; }
        Ok(())
    }
}

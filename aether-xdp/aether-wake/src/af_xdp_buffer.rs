use std::collections::VecDeque;

/// Buffer userspace por porta para segurar frames brutos vindos do socket AF_XDP
/// enquanto `MicroVm::fork_lazy()` inicializa a VM (zero perda de SYN TCP / UDP).
pub struct PortPacketBuffer {
    max_packets_per_port: usize,
    queues: std::collections::HashMap<u16, VecDeque<Vec<u8>>>,
}

impl PortPacketBuffer {
    pub fn new(max_packets_per_port: usize) -> Self {
        Self {
            max_packets_per_port,
            queues: std::collections::HashMap::new(),
        }
    }

    /// Guarda o frame capturado pelo AF_XDP (com limite para evitar exaustão de memória).
    pub fn push(&mut self, dst_port: u16, raw_frame: Vec<u8>) -> bool {
        let q = self.queues.entry(dst_port).or_default();
        if q.len() >= self.max_packets_per_port {
            return false;
        }
        q.push_back(raw_frame);
        true
    }

    /// Drena todos os frames pendentes na ordem exata de chegada para injeção no virtio-net.
    pub fn drain_for_replay(&mut self, dst_port: u16) -> Vec<Vec<u8>> {
        match self.queues.get_mut(&dst_port) {
            Some(q) => q.drain(..).collect(),
            None => Vec::new(),
        }
    }

    pub fn pending_count(&self, dst_port: u16) -> usize {
        self.queues.get(&dst_port).map(|q| q.len()).unwrap_or(0)
    }
}

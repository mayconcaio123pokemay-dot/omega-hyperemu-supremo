use std::collections::BTreeMap;
use std::sync::Arc;

pub const PAGE_SIZE: usize = 4096;

#[derive(Clone)]
pub struct VcpuState {
    pub regs: kvm_bindings::kvm_regs,
    pub sregs: kvm_bindings::kvm_sregs,
}

/// Nó imutável de uma árvore de snapshots CoW: só o delta desde `parent`.
pub struct Snapshot {
    pub id: u64,
    pub parent: Option<Arc<Snapshot>>,
    pub dirty_pages: BTreeMap<u64, Box<[u8; PAGE_SIZE]>>,
    pub vcpu: VcpuState,
}

impl Snapshot {
    pub fn from_full_memory(id: u64, mem: &[u8], vcpu: VcpuState) -> Arc<Self> {
        let mut dirty_pages = BTreeMap::new();
        for (i, chunk) in mem.chunks_exact(PAGE_SIZE).enumerate() {
            if chunk.iter().any(|&b| b != 0) {
                let mut page = Box::new([0u8; PAGE_SIZE]);
                page.copy_from_slice(chunk);
                dirty_pages.insert((i * PAGE_SIZE) as u64, page);
            }
        }
        Arc::new(Self { id, parent: None, dirty_pages, vcpu })
    }

    pub fn checkpoint_delta(
        id: u64,
        parent: Arc<Snapshot>,
        guest_mem: &[u8],
        dirty_bitmap: &[u64],
        vcpu: VcpuState,
    ) -> Arc<Self> {
        let mut dirty_pages = BTreeMap::new();
        for (word_idx, &word) in dirty_bitmap.iter().enumerate() {
            let mut bits = word;
            while bits != 0 {
                let bit = bits.trailing_zeros() as usize;
                let offset = (word_idx * 64 + bit) * PAGE_SIZE;
                if offset + PAGE_SIZE <= guest_mem.len() {
                    let mut page = Box::new([0u8; PAGE_SIZE]);
                    page.copy_from_slice(&guest_mem[offset..offset + PAGE_SIZE]);
                    dirty_pages.insert(offset as u64, page);
                }
                bits &= bits - 1;
            }
        }
        Arc::new(Self { id, parent: Some(parent), dirty_pages, vcpu })
    }

    pub fn read_page(&self, gpa: u64) -> Option<&[u8; PAGE_SIZE]> {
        let mut cursor = Some(self);
        while let Some(node) = cursor {
            if let Some(page) = node.dirty_pages.get(&gpa) {
                return Some(page);
            }
            cursor = node.parent.as_deref();
        }
        None
    }

    pub fn materialize_into(&self, target: &mut [u8]) {
        target.fill(0);
        let mut chain = Vec::new();
        let mut cursor = Some(self);
        while let Some(node) = cursor {
            chain.push(node);
            cursor = node.parent.as_deref();
        }
        for node in chain.into_iter().rev() {
            for (&gpa, page) in &node.dirty_pages {
                let off = gpa as usize;
                if off + PAGE_SIZE <= target.len() {
                    target[off..off + PAGE_SIZE].copy_from_slice(&**page);
                }
            }
        }
    }
}

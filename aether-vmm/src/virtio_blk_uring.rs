use std::collections::HashMap;
use std::fs::{File, OpenOptions};
use std::os::unix::io::AsRawFd;

use io_uring::{opcode, types, IoUring};

const SECTOR_SIZE: u64 = 512;
const VIRTIO_BLK_T_IN: u32 = 0;
const VIRTIO_BLK_T_OUT: u32 = 1;
const VIRTIO_BLK_T_FLUSH: u32 = 4;

const VIRTIO_BLK_S_OK: u8 = 0;
const VIRTIO_BLK_S_IOERR: u8 = 1;
const VIRTIO_BLK_S_UNSUPP: u8 = 2;

#[repr(C)]
#[derive(Copy, Clone, Debug)]
pub struct VirtioBlkReqHdr {
    pub req_type: u32,
    pub reserved: u32,
    pub sector: u64,
}

struct InFlightReq {
    head_desc_idx: u16,
    status_gpa: u64,
}

pub struct BlkDescChain {
    pub head_idx: u16,
    pub hdr: VirtioBlkReqHdr,
    pub data_gpa: u64,
    pub data_len: u32,
    pub status_gpa: u64,
}

pub struct VirtioBlkUring {
    disk: File,
    ring: IoUring,
    in_flight: HashMap<u64, InFlightReq>,
    next_user_data: u64,
    guest_mem_ptr: *mut u8,
    guest_mem_len: usize,
}

impl VirtioBlkUring {
    pub fn new(
        image_path: &str,
        queue_depth: u32,
        guest_mem_ptr: *mut u8,
        guest_mem_len: usize,
    ) -> Result<Self, String> {
        let disk = OpenOptions::new()
            .read(true)
            .write(true)
            .create(true)
            .open(image_path)
            .map_err(|e| format!("Falha ao abrir imagem '{image_path}': {e}"))?;

        let ring = IoUring::new(queue_depth)
            .map_err(|e| format!("Falha ao inicializar io_uring: {e}"))?;

        Ok(Self {
            disk,
            ring,
            in_flight: HashMap::new(),
            next_user_data: 1,
            guest_mem_ptr,
            guest_mem_len,
        })
    }

    #[inline]
    fn gpa_to_ptr(&self, gpa: u64, len: usize) -> Option<*mut u8> {
        let start = gpa as usize;
        if start.checked_add(len)? > self.guest_mem_len {
            return None;
        }
        Some(unsafe { self.guest_mem_ptr.add(start) })
    }

    pub fn enqueue(&mut self, chain: BlkDescChain) -> Result<Option<(u16, u32)>, String> {
        let user_data = self.next_user_data;
        self.next_user_data += 1;

        let fd = types::Fd(self.disk.as_raw_fd());
        let file_offset = chain.hdr.sector.saturating_mul(SECTOR_SIZE);

        let sqe = match chain.hdr.req_type {
            VIRTIO_BLK_T_IN => {
                let dst = match self.gpa_to_ptr(chain.data_gpa, chain.data_len as usize) {
                    Some(p) => p,
                    None => return Ok(Some(self.fail_now(chain, VIRTIO_BLK_S_IOERR))),
                };
                opcode::Read::new(fd, dst, chain.data_len)
                    .offset(file_offset)
                    .build()
                    .user_data(user_data)
            }
            VIRTIO_BLK_T_OUT => {
                let src = match self.gpa_to_ptr(chain.data_gpa, chain.data_len as usize) {
                    Some(p) => p as *const u8,
                    None => return Ok(Some(self.fail_now(chain, VIRTIO_BLK_S_IOERR))),
                };
                opcode::Write::new(fd, src, chain.data_len)
                    .offset(file_offset)
                    .build()
                    .user_data(user_data)
            }
            VIRTIO_BLK_T_FLUSH => opcode::Fsync::new(fd).build().user_data(user_data),
            _ => return Ok(Some(self.fail_now(chain, VIRTIO_BLK_S_UNSUPP))),
        };

        unsafe {
            self.ring
                .submission()
                .push(&sqe)
                .map_err(|_| "io_uring SQ cheio".to_string())?;
        }

        self.in_flight.insert(
            user_data,
            InFlightReq {
                head_desc_idx: chain.head_idx,
                status_gpa: chain.status_gpa,
            },
        );
        Ok(None)
    }

    pub fn submit_batch(&self) -> Result<usize, String> {
        self.ring
            .submit()
            .map_err(|e| format!("io_uring submit falhou: {e}"))
    }

    pub fn drain_completions(&mut self) -> Vec<(u16, u32)> {
        let mut completed = Vec::new();
        let mut cq_results = Vec::new();
        for cqe in self.ring.completion() {
            cq_results.push((cqe.user_data(), cqe.result()));
        }
        for (user_data, result) in cq_results {
            if let Some(req) = self.in_flight.remove(&user_data) {
                let (status, len) = if result >= 0 {
                    (VIRTIO_BLK_S_OK, result as u32 + 1)
                } else {
                    (VIRTIO_BLK_S_IOERR, 1)
                };
                self.write_status(req.status_gpa, status);
                completed.push((req.head_desc_idx, len));
            }
        }
        completed
    }

    fn write_status(&self, status_gpa: u64, status: u8) {
        if let Some(ptr) = self.gpa_to_ptr(status_gpa, 1) {
            unsafe { ptr.write_volatile(status) };
        }
    }

    fn fail_now(&self, chain: BlkDescChain, status: u8) -> (u16, u32) {
        self.write_status(chain.status_gpa, status);
        (chain.head_idx, 1)
    }
}

impl Drop for VirtioBlkUring {
    fn drop(&mut self) {
        // Garante que nenhuma leitura/escrita em andamento toque na RAM após o munmap
        if !self.in_flight.is_empty() {
            let _ = self.ring.submit_and_wait(self.in_flight.len());
            let _ = self.drain_completions();
        }
    }
}

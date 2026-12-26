use std::ffi::c_void;
use std::os::unix::io::AsRawFd;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::Arc;
use std::thread::{self, JoinHandle};

use userfaultfd::{Event, Uffd, UffdBuilder};

use crate::cow_mem::{Snapshot, PAGE_SIZE};

pub struct UffdPager {
    stop: Arc<AtomicBool>,
    handle: Option<JoinHandle<()>>,
}

impl UffdPager {
    pub fn start(
        mem_ptr: *mut u8,
        mem_len: usize,
        snapshot: Arc<Snapshot>,
    ) -> Result<Self, String> {
        // non_blocking(true) + poll() evita deadlock no Drop quando não há page faults pendentes
        let uffd: Uffd = UffdBuilder::new()
            .close_on_exec(true)
            .non_blocking(true)
            .create()
            .map_err(|e| format!("Falha ao criar userfaultfd: {e}"))?;

        uffd.register(mem_ptr as *mut c_void, mem_len)
            .map_err(|e| format!("Falha em uffd.register: {e}"))?;

        let base_addr = mem_ptr as usize;
        let stop = Arc::new(AtomicBool::new(false));
        let stop_flag = stop.clone();

        let handle = thread::Builder::new()
            .name("aether-uffd-pager".into())
            .spawn(move || {
                Self::event_loop(uffd, base_addr, mem_len, snapshot, stop_flag);
            })
            .map_err(|e| format!("Falha ao iniciar thread do pager: {e}"))?;

        Ok(Self {
            stop,
            handle: Some(handle),
        })
    }

    fn event_loop(
        uffd: Uffd,
        base_addr: usize,
        mem_len: usize,
        snapshot: Arc<Snapshot>,
        stop: Arc<AtomicBool>,
    ) {
        let mut pfd = libc::pollfd {
            fd: uffd.as_raw_fd(),
            events: libc::POLLIN,
            revents: 0,
        };

        while !stop.load(Ordering::Relaxed) {
            // Espera até 20 ms por um evento; se não chegar, recheca `stop` e sai limpo no Drop
            let ready = unsafe { libc::poll(&mut pfd, 1, 20) };
            if ready < 0 {
                if std::io::Error::last_os_error().raw_os_error() == Some(libc::EINTR) {
                    continue;
                }
                break;
            }
            if ready == 0 {
                continue;
            }

            let event = match uffd.read_event() {
                Ok(Some(ev)) => ev,
                Ok(None) => continue,
                Err(_) => break,
            };

            if let Event::Pagefault { addr, .. } = event {
                let page_addr = (addr as usize) & !(PAGE_SIZE - 1);
                if page_addr < base_addr || page_addr >= base_addr + mem_len {
                    continue;
                }
                let gpa = (page_addr - base_addr) as u64;
                let dst = page_addr as *mut c_void;

                let res = match snapshot.read_page(gpa) {
                    Some(page_data) => unsafe {
                        uffd.copy(
                            page_data.as_ptr() as *const c_void,
                            dst,
                            PAGE_SIZE,
                            true,
                        )
                        .map(|_| ())
                    },
                    None => unsafe { uffd.zeropage(dst, PAGE_SIZE, true).map(|_| ()) },
                };

                if let Err(e) = res {
                    eprintln!("[uffd] erro ao resolver GPA 0x{gpa:x}: {e}");
                }
            }
        }
    }
}

impl Drop for UffdPager {
    fn drop(&mut self) {
        self.stop.store(true, Ordering::Relaxed);
        if let Some(h) = self.handle.take() {
            let _ = h.join();
        }
    }
}

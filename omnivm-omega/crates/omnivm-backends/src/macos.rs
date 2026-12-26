use crate::{Backend, BackendStatus};
use omnivm_core::HostCapabilities;

/// macOS / Hypervisor Framework: contrato definido, sem código ainda.
pub struct MacosHvf;

impl Backend for MacosHvf {
    fn nome(&self) -> &'static str {
        "macOS/HVF"
    }

    fn status(&self, host: &HostCapabilities) -> BackendStatus {
        BackendStatus {
            nome: self.nome(),
            disponivel: false,
            motivo: if host.os == "macos" {
                "backend HVF ainda não implementado nesta fase".into()
            } else {
                format!("hospedeiro {} não é macOS", host.os)
            },
        }
    }
}

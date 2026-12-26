use crate::{Backend, BackendStatus};
use omnivm_core::HostCapabilities;

/// Windows / WHPX: contrato definido, implementação ainda não.
/// Declarar disponível sem código seria violar a filosofia OMNIVM.
pub struct WindowsWhpx;

impl Backend for WindowsWhpx {
    fn nome(&self) -> &'static str {
        "Windows/WHPX"
    }

    fn status(&self, host: &HostCapabilities) -> BackendStatus {
        BackendStatus {
            nome: self.nome(),
            disponivel: false,
            motivo: if host.os == "windows" {
                "backend WHPX ainda não implementado nesta fase".into()
            } else {
                format!("hospedeiro {} não é Windows", host.os)
            },
        }
    }
}

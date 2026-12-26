use crate::{Backend, BackendStatus};
use omnivm_core::HostCapabilities;

/// Linux / KVM: utilizável só quando /dev/kvm abre de verdade.
/// O guest KVM real roda pelo backend do núcleo HYPEREMU em C
/// (comando kvm-teste, provado no Codespaces).
pub struct LinuxKvm;

impl Backend for LinuxKvm {
    fn nome(&self) -> &'static str {
        "Linux/KVM"
    }

    fn status(&self, host: &HostCapabilities) -> BackendStatus {
        if host.os != "linux" && !host.android {
            return BackendStatus {
                nome: self.nome(),
                disponivel: false,
                motivo: format!("hospedeiro {} não é Linux", host.os),
            };
        }
        if host.kvm_usable {
            BackendStatus {
                nome: self.nome(),
                disponivel: true,
                motivo: "/dev/kvm acessível; guest real via HYPEREMU kvm-teste".into(),
            }
        } else if host.kvm_present {
            BackendStatus {
                nome: self.nome(),
                disponivel: false,
                motivo: "/dev/kvm existe mas não abre (permissão)".into(),
            }
        } else {
            BackendStatus {
                nome: self.nome(),
                disponivel: false,
                motivo: "sem /dev/kvm neste hospedeiro".into(),
            }
        }
    }
}

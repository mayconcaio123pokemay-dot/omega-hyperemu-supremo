use crate::{Backend, BackendStatus};
use omnivm_core::HostCapabilities;

/// Android / NDK: não é "mais um Linux desktop". Permissões do app,
/// SELinux e restrições de virtualização decidem. No G9 Play o
/// caminho provado é emulação+JIT ARM64 dentro do Andronix/UserLAnd,
/// não hipervisor do Android.
pub struct AndroidNdk;

impl Backend for AndroidNdk {
    fn nome(&self) -> &'static str {
        "Android/NDK"
    }

    fn status(&self, host: &HostCapabilities) -> BackendStatus {
        if host.android {
            BackendStatus {
                nome: self.nome(),
                disponivel: host.jit_native,
                motivo: if host.jit_native {
                    "emulação + Ω-JIT ARM64 utilizáveis; hipervisor Android não presumido"
                        .into()
                } else {
                    "sem JIT nativo nesta arquitetura Android".into()
                },
            }
        } else {
            BackendStatus {
                nome: self.nome(),
                disponivel: false,
                motivo: format!("hospedeiro {} não é Android", host.os),
            }
        }
    }
}

//! Ω-BACKEND MANAGER: adaptadores por sistema operacional.
//! Falha de um backend não compromete o núcleo; backend sem
//! implementação funcional se declara indisponível, sem fingir.

pub mod android;
pub mod linux;
pub mod macos;
pub mod windows;

use omnivm_core::{HostCapabilities, OmniError, Resultado};

#[derive(Debug, Clone)]
pub struct BackendStatus {
    pub nome: &'static str,
    pub disponivel: bool,
    pub motivo: String,
}

pub trait Backend {
    fn nome(&self) -> &'static str;
    fn status(&self, host: &HostCapabilities) -> BackendStatus;
    fn exigir(&self, host: &HostCapabilities) -> Resultado<()> {
        let status = self.status(host);
        if status.disponivel {
            Ok(())
        } else {
            Err(OmniError::BackendIndisponivel(format!(
                "{}: {}",
                status.nome, status.motivo
            )))
        }
    }
}

pub fn todos(host: &HostCapabilities) -> Vec<BackendStatus> {
    vec![
        linux::LinuxKvm.status(host),
        windows::WindowsWhpx.status(host),
        macos::MacosHvf.status(host),
        android::AndroidNdk.status(host),
    ]
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn backends_respondem_com_motivo() {
        let host = HostCapabilities::detect();
        let lista = todos(&host);
        assert_eq!(lista.len(), 4);
        for status in &lista {
            assert!(!status.motivo.is_empty(), "{} sem motivo", status.nome);
        }
        // Fora do Windows, WHPX não pode se declarar disponível.
        if host.os != "windows" {
            assert!(!windows::WindowsWhpx.status(&host).disponivel);
        }
        if host.os != "macos" {
            assert!(!macos::MacosHvf.status(&host).disponivel);
        }
    }
}

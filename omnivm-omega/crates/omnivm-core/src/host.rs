use std::env;
use std::fs;
use std::path::Path;

/// Ω-HARDWARE DETECTOR: distingue detectado de utilizável.
/// Nada aqui presume suporte: KVM só é "utilizável" se /dev/kvm abrir.
#[derive(Debug, Clone)]
pub struct HostCapabilities {
    pub os: String,
    pub architecture: String,
    pub logical_cpus: usize,
    pub ram_total_mb: u64,
    pub cpu_model: String,
    pub virt_flags: bool,
    pub kvm_present: bool,
    pub kvm_usable: bool,
    pub android: bool,
    pub jit_native: bool,
}

impl HostCapabilities {
    pub fn detect() -> Self {
        let architecture = env::consts::ARCH.to_string();
        let kvm_present = Path::new("/dev/kvm").exists();
        let kvm_usable = kvm_present
            && fs::OpenOptions::new()
                .read(true)
                .write(true)
                .open("/dev/kvm")
                .is_ok();
        Self {
            os: env::consts::OS.to_string(),
            jit_native: matches!(architecture.as_str(), "x86_64" | "aarch64"),
            architecture,
            logical_cpus: std::thread::available_parallelism()
                .map(|n| n.get())
                .unwrap_or(1),
            ram_total_mb: ram_total_mb(),
            cpu_model: cpu_model(),
            virt_flags: virt_flags(),
            kvm_present,
            kvm_usable,
            android: env::var_os("ANDROID_ROOT").is_some()
                || Path::new("/system/build.prop").exists(),
        }
    }

    /// Virtualização de hardware realmente utilizável neste hospedeiro.
    pub fn hardware_virtualization(&self) -> bool {
        self.kvm_usable
    }

    pub fn resumo_json(&self) -> String {
        format!(
            "{{\"os\":\"{}\",\"arquitetura\":\"{}\",\"cpus\":{},\"ram_mb\":{},\
             \"cpu\":\"{}\",\"flags_virt\":{},\"kvm_presente\":{},\
             \"kvm_utilizavel\":{},\"android\":{},\"jit_nativo\":{}}}",
            self.os,
            self.architecture,
            self.logical_cpus,
            self.ram_total_mb,
            self.cpu_model.replace('"', "'"),
            self.virt_flags,
            self.kvm_present,
            self.kvm_usable,
            self.android,
            self.jit_native
        )
    }
}

fn ram_total_mb() -> u64 {
    if let Ok(texto) = fs::read_to_string("/proc/meminfo") {
        for linha in texto.lines() {
            if let Some(resto) = linha.strip_prefix("MemTotal:") {
                if let Some(kb) = resto
                    .split_whitespace()
                    .next()
                    .and_then(|v| v.parse::<u64>().ok())
                {
                    return kb / 1024;
                }
            }
        }
    }
    0
}

fn cpu_model() -> String {
    if let Ok(texto) = fs::read_to_string("/proc/cpuinfo") {
        for linha in texto.lines() {
            if let Some((chave, valor)) = linha.split_once(':') {
                let chave = chave.trim();
                if chave == "model name" || chave == "Model" || chave == "Hardware" {
                    return valor.trim().to_string();
                }
            }
        }
    }
    "desconhecido".to_string()
}

fn virt_flags() -> bool {
    if let Ok(texto) = fs::read_to_string("/proc/cpuinfo") {
        return texto
            .split(|c: char| c.is_whitespace() || c == ':')
            .any(|token| matches!(token, "vmx" | "svm" | "hypervisor"));
    }
    false
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn detector_responde_sem_presumir() {
        let host = HostCapabilities::detect();
        assert!(!host.os.is_empty());
        assert!(!host.architecture.is_empty());
        assert!(host.logical_cpus >= 1);
        if !host.kvm_present {
            assert!(!host.kvm_usable);
            assert!(!host.hardware_virtualization());
        }
        assert!(host.resumo_json().contains("\"arquitetura\""));
    }
}

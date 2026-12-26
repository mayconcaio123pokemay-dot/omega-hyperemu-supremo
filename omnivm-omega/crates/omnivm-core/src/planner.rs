use crate::error::{OmniError, Resultado};
use crate::host::HostCapabilities;

#[derive(Debug, Clone, PartialEq, Eq)]
pub enum ExecutionMode {
    NativeVirtualization,
    DynamicTranslation,
    FullEmulation,
}

impl ExecutionMode {
    pub fn nome(&self) -> &'static str {
        match self {
            ExecutionMode::NativeVirtualization => "Ω-Hypervisor (nativo)",
            ExecutionMode::DynamicTranslation => "Ω-JIT (tradução dinâmica)",
            ExecutionMode::FullEmulation => "Ω-System (emulação completa)",
        }
    }
}

/// Motores que existem de verdade neste build/hospedeiro.
/// Correção de engenharia do OMNIVM v0.2: arquitetura listada não
/// basta; o planner só escolhe motor com implementação funcional.
#[derive(Debug, Clone)]
pub struct EngineCapabilities {
    pub native_virtualization: bool,
    pub dynamic_translation: bool,
    pub full_emulation: bool,
    pub hyperemu_present: bool,
}

impl EngineCapabilities {
    /// Deriva dos fatos: KVM utilizável, JIT nativo da arquitetura
    /// do hospedeiro e presença do núcleo HYPEREMU em C.
    pub fn detect(host: &HostCapabilities, hyperemu_present: bool) -> Self {
        Self {
            native_virtualization: host.kvm_usable && hyperemu_present,
            dynamic_translation: host.jit_native && hyperemu_present,
            full_emulation: hyperemu_present,
            hyperemu_present,
        }
    }
}

pub fn select_mode(
    host: &HostCapabilities,
    guest_arch: &str,
    engines: &EngineCapabilities,
) -> Resultado<ExecutionMode> {
    // Guest da mesma arquitetura com KVM utilizável: hipervisor.
    if host.architecture == guest_arch
        && host.hardware_virtualization()
        && engines.native_virtualization
    {
        return Ok(ExecutionMode::NativeVirtualization);
    }
    // Ω64 tem JIT nativo provado em x86_64 e ARM64.
    if guest_arch == "omega64" && engines.dynamic_translation {
        return Ok(ExecutionMode::DynamicTranslation);
    }
    // Ω64/RISC-V64 têm emulação completa funcional no HYPEREMU.
    if matches!(guest_arch, "omega64" | "riscv64") && engines.full_emulation {
        return Ok(ExecutionMode::FullEmulation);
    }
    Err(OmniError::NenhumMotor(format!(
        "guest {guest_arch} em hospedeiro {} sem motor funcional \
         (kvm_utilizavel={}, jit={}, hyperemu={})",
        host.architecture, host.kvm_usable, host.jit_native, engines.hyperemu_present
    )))
}

#[cfg(test)]
mod tests {
    use super::*;

    fn host(arch: &str, kvm: bool) -> HostCapabilities {
        HostCapabilities {
            os: "linux".into(),
            architecture: arch.into(),
            logical_cpus: 4,
            ram_total_mb: 8192,
            cpu_model: "teste".into(),
            virt_flags: kvm,
            kvm_present: kvm,
            kvm_usable: kvm,
            android: false,
            jit_native: matches!(arch, "x86_64" | "aarch64"),
        }
    }

    #[test]
    fn planner_escolhe_motor_real() {
        let h = host("x86_64", false);
        let e = EngineCapabilities::detect(&h, true);
        assert_eq!(
            select_mode(&h, "omega64", &e).unwrap(),
            ExecutionMode::DynamicTranslation
        );
        assert_eq!(
            select_mode(&h, "riscv64", &e).unwrap(),
            ExecutionMode::FullEmulation
        );
        // x86_64 sem KVM não pode fingir hipervisor.
        assert!(select_mode(&h, "x86_64", &e).is_err());
    }

    #[test]
    fn planner_usa_kvm_quando_utilizavel() {
        let h = host("x86_64", true);
        let e = EngineCapabilities::detect(&h, true);
        assert_eq!(
            select_mode(&h, "x86_64", &e).unwrap(),
            ExecutionMode::NativeVirtualization
        );
    }

    #[test]
    fn sem_hyperemu_nenhum_motor() {
        let h = host("aarch64", false);
        let e = EngineCapabilities::detect(&h, false);
        assert!(select_mode(&h, "omega64", &e).is_err());
    }
}

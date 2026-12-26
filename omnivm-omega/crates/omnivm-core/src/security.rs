use crate::config::VmConfig;
use crate::error::{OmniError, Resultado};
use crate::host::HostCapabilities;

/// Ω-SECURITY: políticas aplicadas antes de qualquer execução.
/// Nenhum recurso é declarado seguro sem limite verificável.
#[derive(Debug, Clone)]
pub struct SecurityPolicy {
    pub max_cores: u32,
    pub max_memory_mb: u64,
    pub require_secure_mode: bool,
}

impl SecurityPolicy {
    pub fn para_hospedeiro(host: &HostCapabilities) -> Self {
        Self {
            max_cores: (host.logical_cpus as u32).clamp(1, 16),
            // Nunca promete mais RAM do que o hospedeiro tem.
            max_memory_mb: if host.ram_total_mb > 0 {
                host.ram_total_mb
            } else {
                1024
            },
            require_secure_mode: false,
        }
    }

    pub fn autorizar(&self, config: &VmConfig) -> Resultado<()> {
        config.validate()?;
        if config.cpu_cores > self.max_cores {
            return Err(OmniError::Config(format!(
                "{} cores acima do limite de segurança {}",
                config.cpu_cores, self.max_cores
            )));
        }
        if config.memory_mb > self.max_memory_mb {
            return Err(OmniError::Config(format!(
                "{} MB acima da RAM do hospedeiro ({} MB)",
                config.memory_mb, self.max_memory_mb
            )));
        }
        if self.require_secure_mode && !config.secure {
            return Err(OmniError::Config(
                "política exige modo seguro (--seguro)".into(),
            ));
        }
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn politica_bloqueia_excesso() {
        let host = HostCapabilities::detect();
        let policy = SecurityPolicy::para_hospedeiro(&host);
        let ok = VmConfig::new("ok", "omega64", 1, 128);
        assert!(policy.autorizar(&ok).is_ok());
        let excesso = VmConfig::new("x", "omega64", 1, policy.max_memory_mb + 1024);
        assert!(policy.autorizar(&excesso).is_err());
    }
}

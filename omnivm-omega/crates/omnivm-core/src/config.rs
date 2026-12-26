use crate::error::{OmniError, Resultado};

/// Arquiteturas de guest que o HYPEREMU executa de verdade hoje.
pub const ARQUITETURAS_SUPORTADAS: [&str; 4] = ["omega64", "riscv64", "x86_64", "aarch64"];

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct VmConfig {
    pub name: String,
    pub architecture: String,
    pub cpu_cores: u32,
    pub memory_mb: u64,
    pub guest: Option<String>,
    pub secure: bool,
}

impl VmConfig {
    pub fn new(name: &str, architecture: &str, cpu_cores: u32, memory_mb: u64) -> Self {
        Self {
            name: name.to_string(),
            architecture: architecture.to_string(),
            cpu_cores,
            memory_mb,
            guest: None,
            secure: false,
        }
    }

    pub fn validate(&self) -> Resultado<()> {
        if self.name.trim().is_empty() {
            return Err(OmniError::Config("nome da VM vazio".into()));
        }
        if self.cpu_cores == 0 {
            return Err(OmniError::Config(
                "a VM precisa de pelo menos uma vCPU".into(),
            ));
        }
        if self.cpu_cores > 16 {
            return Err(OmniError::Config(
                "o HYPEREMU suporta no máximo 16 cores".into(),
            ));
        }
        if self.memory_mb < 64 {
            return Err(OmniError::Config("memória mínima: 64 MB".into()));
        }
        if self.architecture.trim().is_empty() {
            return Err(OmniError::Config("arquitetura não informada".into()));
        }
        if !ARQUITETURAS_SUPORTADAS.contains(&self.architecture.as_str()) {
            return Err(OmniError::Config(format!(
                "arquitetura {} sem motor funcional (suportadas: {})",
                self.architecture,
                ARQUITETURAS_SUPORTADAS.join(", ")
            )));
        }
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn config_valida_passa() {
        assert!(VmConfig::new("teste", "omega64", 4, 256).validate().is_ok());
    }

    #[test]
    fn config_invalida_falha_com_motivo() {
        assert!(VmConfig::new("", "omega64", 1, 256).validate().is_err());
        assert!(VmConfig::new("x", "omega64", 0, 256).validate().is_err());
        assert!(VmConfig::new("x", "omega64", 1, 32).validate().is_err());
        assert!(VmConfig::new("x", "sparc", 1, 256).validate().is_err());
    }
}

use crate::config::VmConfig;
use crate::error::{OmniError, Resultado};
use std::collections::HashMap;

#[derive(Debug, Clone, PartialEq, Eq)]
pub enum VmState {
    Created,
    Starting,
    Running,
    Paused,
    Stopped,
    Failed,
}

impl VmState {
    pub fn nome(&self) -> &'static str {
        match self {
            VmState::Created => "Created",
            VmState::Starting => "Starting",
            VmState::Running => "Running",
            VmState::Paused => "Paused",
            VmState::Stopped => "Stopped",
            VmState::Failed => "Failed",
        }
    }

    fn transicao_valida(&self, para: &VmState) -> bool {
        use VmState::*;
        matches!(
            (self, para),
            (Created, Starting)
                | (Created, Stopped)
                | (Starting, Running)
                | (Starting, Failed)
                | (Running, Paused)
                | (Running, Stopped)
                | (Running, Failed)
                | (Paused, Running)
                | (Paused, Stopped)
                | (Paused, Failed)
                | (Failed, Stopped)
        )
    }
}

#[derive(Debug, Clone)]
pub struct VirtualMachine {
    pub id: u64,
    pub config: VmConfig,
    pub state: VmState,
    pub exit_code: Option<i32>,
}

pub struct VmManager {
    machines: HashMap<u64, VirtualMachine>,
    next_id: u64,
}

impl VmManager {
    pub fn new() -> Self {
        Self {
            machines: HashMap::new(),
            next_id: 1,
        }
    }

    pub fn create(&mut self, config: VmConfig) -> Resultado<u64> {
        config.validate()?;
        let id = self.next_id;
        self.next_id += 1;
        self.machines.insert(
            id,
            VirtualMachine {
                id,
                config,
                state: VmState::Created,
                exit_code: None,
            },
        );
        Ok(id)
    }

    pub fn get(&self, id: u64) -> Option<&VirtualMachine> {
        self.machines.get(&id)
    }

    pub fn set_state(&mut self, id: u64, new_state: VmState) -> Resultado<()> {
        let vm = self
            .machines
            .get_mut(&id)
            .ok_or(OmniError::MaquinaInexistente(id))?;
        if !vm.state.transicao_valida(&new_state) {
            return Err(OmniError::TransicaoInvalida {
                de: vm.state.nome().to_string(),
                para: new_state.nome().to_string(),
            });
        }
        vm.state = new_state;
        Ok(())
    }

    pub fn finish(&mut self, id: u64, exit_code: i32) -> Resultado<()> {
        self.set_state(id, VmState::Stopped)?;
        if let Some(vm) = self.machines.get_mut(&id) {
            vm.exit_code = Some(exit_code);
        }
        Ok(())
    }

    pub fn count(&self) -> usize {
        self.machines.len()
    }
}

impl Default for VmManager {
    fn default() -> Self {
        Self::new()
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn ciclo_de_vida_completo() {
        let mut m = VmManager::new();
        let id = m
            .create(VmConfig::new("omega", "omega64", 2, 256))
            .unwrap();
        m.set_state(id, VmState::Starting).unwrap();
        m.set_state(id, VmState::Running).unwrap();
        m.set_state(id, VmState::Paused).unwrap();
        m.set_state(id, VmState::Running).unwrap();
        m.finish(id, 0).unwrap();
        assert_eq!(m.get(id).unwrap().exit_code, Some(0));
        assert_eq!(m.count(), 1);
    }

    #[test]
    fn transicao_invalida_e_rejeitada() {
        let mut m = VmManager::new();
        let id = m
            .create(VmConfig::new("omega", "omega64", 1, 128))
            .unwrap();
        // Created -> Running pula o Starting: inválido.
        assert!(m.set_state(id, VmState::Running).is_err());
        assert!(m.set_state(999, VmState::Stopped).is_err());
    }
}

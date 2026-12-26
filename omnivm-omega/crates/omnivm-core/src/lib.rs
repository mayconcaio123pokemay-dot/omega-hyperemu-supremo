//! Ω-CORE UNIVERSAL do OMNIVM Ω v0.2, fundido ao HYPEREMU.
//!
//! Três camadas do projeto consolidado:
//! - Ω-CORE: gerenciamento, configuração, políticas e ciclo de vida
//! - Ω-ABSTRACTION: contratos comuns (planner, backends)
//! - Ω-SECURITY: limites verificáveis antes da execução
//!
//! Filosofia permanente: nenhum recurso é declarado funcional antes
//! de implementado e testado. O planner só escolhe motor real.

pub mod config;
pub mod error;
pub mod host;
pub mod machine;
pub mod planner;
pub mod security;

pub use config::VmConfig;
pub use error::{OmniError, Resultado};
pub use host::HostCapabilities;
pub use machine::{VirtualMachine, VmManager, VmState};
pub use planner::{select_mode, EngineCapabilities, ExecutionMode};
pub use security::SecurityPolicy;

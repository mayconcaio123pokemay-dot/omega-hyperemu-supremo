use std::fmt;

#[derive(Debug, Clone, PartialEq, Eq)]
pub enum OmniError {
    Config(String),
    TransicaoInvalida { de: String, para: String },
    MaquinaInexistente(u64),
    NenhumMotor(String),
    BackendIndisponivel(String),
    Execucao(String),
}

impl fmt::Display for OmniError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            OmniError::Config(m) => write!(f, "configuração inválida: {m}"),
            OmniError::TransicaoInvalida { de, para } => {
                write!(f, "transição inválida: {de} -> {para}")
            }
            OmniError::MaquinaInexistente(id) => {
                write!(f, "máquina virtual inexistente: {id}")
            }
            OmniError::NenhumMotor(m) => write!(f, "nenhum motor compatível: {m}"),
            OmniError::BackendIndisponivel(m) => write!(f, "backend indisponível: {m}"),
            OmniError::Execucao(m) => write!(f, "falha de execução: {m}"),
        }
    }
}

impl std::error::Error for OmniError {}

pub type Resultado<T> = Result<T, OmniError>;

/// IR linear/SSA minimalista independente de arquitetura (superando o TCG estático).
/// Permite rodar constantes/eliminação de código morto/inlining de helpers antes do emit nativo.
#[derive(Copy, Clone, Debug, PartialEq, Eq)]
pub enum IrOp {
    LoadImm { dst: u8, imm: i64 },
    Add { dst: u8, a: u8, b: u8 },
    AddImm { dst: u8, src: u8, imm: i64 },
    Sub { dst: u8, a: u8, b: u8 },
    Xor { dst: u8, a: u8, b: u8 },
    StoreReg { reg: u8 },
    BranchEq { a: u8, b: u8, target_pc: u64 },
    Halt,
}

#[derive(Clone, Debug)]
pub struct Trace {
    pub entry_pc: u64,
    pub ops: Vec<IrOp>,
    pub exec_count: u64,
}

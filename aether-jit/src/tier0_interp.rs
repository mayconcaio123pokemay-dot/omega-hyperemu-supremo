use crate::ir::IrOp;

/// Tier 0: Interpretador ultra-rápido de baixa latência para código frio (zero custo de JIT).
/// Conta execuções por PC para promover automaticamente laços quentes ao Tier 2.
pub struct Tier0State {
    pub regs: [i64; 32],
    pub pc: u64,
}

impl Tier0State {
    pub fn new(entry_pc: u64) -> Self {
        Self { regs: [0; 32], pc: entry_pc }
    }

    /// Executa uma instrução RISC-V RV64I básica e devolve a IR correspondente (lifting).
    pub fn decode_rv64i(insn: u32, next_pc: u64) -> IrOp {
        let opcode = insn & 0x7F;
        let rd = ((insn >> 7) & 0x1F) as u8;
        let funct3 = (insn >> 12) & 0x7;
        let rs1 = ((insn >> 15) & 0x1F) as u8;
        let rs2 = ((insn >> 20) & 0x1F) as u8;
        let funct7 = (insn >> 25) & 0x7F;

        match opcode {
            // OP-IMM (ADDI)
            0x13 if funct3 == 0x0 => {
                let imm = ((insn as i32) >> 20) as i64;
                IrOp::AddImm { dst: rd, src: rs1, imm }
            }
            // OP (ADD / SUB / XOR)
            0x33 => match (funct3, funct7) {
                (0x0, 0x00) => IrOp::Add { dst: rd, a: rs1, b: rs2 },
                (0x0, 0x20) => IrOp::Sub { dst: rd, a: rs1, b: rs2 },
                (0x4, 0x00) => IrOp::Xor { dst: rd, a: rs1, b: rs2 },
                _ => IrOp::Halt,
            },
            // BRANCH (BEQ)
            0x63 if funct3 == 0x0 => {
                let imm = ((((insn >> 31) & 1) << 12)
                    | (((insn >> 7) & 1) << 11)
                    | (((insn >> 25) & 0x3F) << 5)
                    | (((insn >> 8) & 0xF) << 1)) as i32;
                let signed = (imm << 19) >> 19;
                let target = (next_pc as i64 - 4 + signed as i64) as u64;
                IrOp::BranchEq { a: rs1, b: rs2, target_pc: target }
            }
            _ => IrOp::Halt,
        }
    }

    pub fn exec_op(&mut self, op: IrOp) -> bool {
        match op {
            IrOp::LoadImm { dst, imm } => { if dst != 0 { self.regs[dst as usize] = imm; } }
            IrOp::Add { dst, a, b } => {
                if dst != 0 { self.regs[dst as usize] = self.regs[a as usize].wrapping_add(self.regs[b as usize]); }
            }
            IrOp::AddImm { dst, src, imm } => {
                if dst != 0 { self.regs[dst as usize] = self.regs[src as usize].wrapping_add(imm); }
            }
            IrOp::Sub { dst, a, b } => {
                if dst != 0 { self.regs[dst as usize] = self.regs[a as usize].wrapping_sub(self.regs[b as usize]); }
            }
            IrOp::Xor { dst, a, b } => {
                if dst != 0 { self.regs[dst as usize] = self.regs[a as usize] ^ self.regs[b as usize]; }
            }
            IrOp::BranchEq { a, b, target_pc } => {
                if self.regs[a as usize] == self.regs[b as usize] {
                    self.pc = target_pc;
                    return true;
                }
            }
            IrOp::StoreReg { .. } => {}
            IrOp::Halt => return false,
        }
        // x0 é sempre 0 na arquitetura RISC-V
        self.regs[0] = 0;
        true
    }
}

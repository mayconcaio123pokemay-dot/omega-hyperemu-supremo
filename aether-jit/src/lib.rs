pub mod ir;
pub mod tier0_interp;
pub mod tier2_trace;

use std::collections::HashMap;
use ir::IrOp;
use tier0_interp::Tier0State;
use tier2_trace::{emit_x86_64_stub, optimize_trace};

pub const HOT_THRESHOLD: u64 = 64;

pub struct MultiTierEngine {
    heat: HashMap<u64, u64>,
    pub compiled_traces: HashMap<u64, (Vec<IrOp>, Vec<u8>)>,
}

impl MultiTierEngine {
    pub fn new() -> Self {
        Self {
            heat: HashMap::new(),
            compiled_traces: HashMap::new(),
        }
    }

    pub fn record_and_maybe_compile(&mut self, entry_pc: u64, raw_ops: &[IrOp]) -> bool {
        if self.compiled_traces.contains_key(&entry_pc) {
            return true;
        }
        let count = self.heat.entry(entry_pc).or_insert(0);
        *count += 1;
        if *count >= HOT_THRESHOLD {
            let opt = optimize_trace(raw_ops);
            let mc = emit_x86_64_stub(&opt);
            self.compiled_traces.insert(entry_pc, (opt, mc));
            return true;
        }
        false
    }

    pub fn run_cold(&self, state: &mut Tier0State, insns: &[u32]) {
        for &insn in insns {
            let op = Tier0State::decode_rv64i(insn, state.pc + 4);
            state.pc += 4;
            if !state.exec_op(op) {
                break;
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn tier2_constant_folding_and_x86_stub() {
        let trace = vec![
            IrOp::AddImm { dst: 1, src: 0, imm: 10 },
            IrOp::AddImm { dst: 1, src: 1, imm: 32 },
        ];
        let mut engine = MultiTierEngine::new();
        for _ in 0..HOT_THRESHOLD {
            engine.record_and_maybe_compile(0x1000, &trace);
        }
        let (opt, mc) = engine.compiled_traces.get(&0x1000).expect("trace compilado");
        assert_eq!(opt[1], IrOp::LoadImm { dst: 1, imm: 42 });
        assert_eq!(mc[0], 0x48);
        assert_eq!(mc[1], 0xB8);
        assert_eq!(mc.len(), 11); // mov rax, 42 (10B) + ret (1B)
        assert_eq!(*mc.last().unwrap(), 0xC3);
    }

    #[test]
    fn tier0_rv64i_addi_exec() {
        // ADDI x1, x0, 7
        let addi_x1_7: u32 = (7 << 20) | (0 << 15) | (0 << 12) | (1 << 7) | 0x13;
        let mut st = Tier0State::new(0x0);
        let engine = MultiTierEngine::new();
        engine.run_cold(&mut st, &[addi_x1_7]);
        assert_eq!(st.regs[1], 7);
        assert_eq!(st.regs[0], 0);
    }
}

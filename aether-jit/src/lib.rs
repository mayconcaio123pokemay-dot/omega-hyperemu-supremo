pub mod ir;
pub mod tier0_interp;
pub mod tier2_trace;

use std::collections::HashMap;
use ir::IrOp;
use tier0_interp::Tier0State;
use tier2_trace::{emit_x86_64_stub, optimize_trace};

pub const HOT_THRESHOLD: u64 = 64;

/// Motor multi-tier: Tier 0 (interpreta e conta) -> Tier 2 (trace otimizado + stub x86_64).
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

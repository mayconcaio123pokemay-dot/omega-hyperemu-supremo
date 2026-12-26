use std::collections::HashMap;
use crate::ir::IrOp;

/// Tier 2: Otimizador de Traces Quentes.
/// Ao contrário do TCG (bloco único por vez), funde sequências executadas com frequência,
/// aplica constant folding e remove operações redundantes em cima de x0/constantes.
pub fn optimize_trace(ops: &[IrOp]) -> Vec<IrOp> {
    let mut consts: HashMap<u8, i64> = HashMap::new();
    consts.insert(0, 0); // x0 == 0 sempre

    let mut out = Vec::with_capacity(ops.len());

    for &op in ops {
        match op {
            IrOp::LoadImm { dst, imm } => {
                if dst == 0 { continue; }
                consts.insert(dst, imm);
                out.push(op);
            }
            IrOp::AddImm { dst, src, imm } => {
                if dst == 0 { continue; }
                if let Some(&val) = consts.get(&src) {
                    let folded = val.wrapping_add(imm);
                    consts.insert(dst, folded);
                    out.push(IrOp::LoadImm { dst, imm: folded });
                } else {
                    consts.remove(&dst);
                    out.push(op);
                }
            }
            IrOp::Add { dst, a, b } => {
                if dst == 0 { continue; }
                match (consts.get(&a), consts.get(&b)) {
                    (Some(&va), Some(&vb)) => {
                        let folded = va.wrapping_add(vb);
                        consts.insert(dst, folded);
                        out.push(IrOp::LoadImm { dst, imm: folded });
                    }
                    _ => {
                        consts.remove(&dst);
                        out.push(op);
                    }
                }
            }
            IrOp::Sub { dst, a, b } => {
                if dst == 0 { continue; }
                match (consts.get(&a), consts.get(&b)) {
                    (Some(&va), Some(&vb)) => {
                        let folded = va.wrapping_sub(vb);
                        consts.insert(dst, folded);
                        out.push(IrOp::LoadImm { dst, imm: folded });
                    }
                    _ => {
                        consts.remove(&dst);
                        out.push(op);
                    }
                }
            }
            IrOp::Xor { dst, a, b } => {
                if dst == 0 { continue; }
                match (consts.get(&a), consts.get(&b)) {
                    (Some(&va), Some(&vb)) => {
                        let folded = va ^ vb;
                        consts.insert(dst, folded);
                        out.push(IrOp::LoadImm { dst, imm: folded });
                    }
                    _ => {
                        consts.remove(&dst);
                        out.push(op);
                    }
                }
            }
            other => {
                if let IrOp::BranchEq { .. } = other {
                    // Limpa constantes após branch condicional
                    consts.retain(|&k, _| k == 0);
                }
                out.push(other);
            }
        }
    }

    out
}

/// Emissor x86_64 mínimo para ilustrar geração nativa direta do trace otimizado (Tier 2).
/// Em produção, gera código executável em página mmap(PROT_READ|PROT_EXEC).
pub fn emit_x86_64_stub(ops: &[IrOp]) -> Vec<u8> {
    let mut code = Vec::new();
    let mut last_imm: Option<i64> = None;
    for &op in ops {
        if let IrOp::LoadImm { dst, imm } = op {
            if dst == 1 {
                last_imm = Some(imm);
            }
        }
    }
    if let Some(imm) = last_imm {
        // mov rax, imm64 (48 B8 <8 bytes>) — apenas o valor final dobrado
        code.extend_from_slice(&[0x48, 0xB8]);
        code.extend_from_slice(&imm.to_le_bytes());
    }
    // ret (C3)
    code.push(0xC3);
    code
}

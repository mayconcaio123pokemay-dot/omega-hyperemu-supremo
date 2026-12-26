# OMNIVM Ω — Engenharia oficial v0.2 (fundido ao HYPEREMU)

Núcleo universal em Rust com backends por sistema operacional,
fundido ao núcleo de execução HYPEREMU em C. Plataformas-alvo:
Android, Linux, Windows e macOS. Prioridades: desempenho,
compatibilidade, segurança e estabilidade.

Filosofia permanente: **nenhum recurso é declarado funcional antes
de implementado e testado.** Backend sem código se declara
indisponível com o motivo.

## Camadas

- **Ω-CORE** (`crates/omnivm-core`): config validada, Ω-Hardware
  Detector real, planner que só escolhe motor funcional, máquina
  de estados das VMs e Ω-Security com limites do hospedeiro.
- **Ω-BACKENDS** (`crates/omnivm-backends`): Linux/KVM (utilizável
  só com /dev/kvm aberto), Windows/WHPX e macOS/HVF (contrato,
  ainda sem implementação), Android/NDK (emulação+JIT, sem presumir
  hipervisor).
- **Ω-CONTROL** (`crates/omnivm-cli`, binário `omnivm`): diagnostico,
  plano, executar guest de verdade pelo HYPEREMU e kvm-teste.

## Uso

```bash
make            # na raiz do HYPEREMU: compila o núcleo em C
cargo test --manifest-path omnivm-omega/Cargo.toml
cargo run --manifest-path omnivm-omega/Cargo.toml -- diagnostico
cargo run --manifest-path omnivm-omega/Cargo.toml -- plano --arquitetura riscv64
cargo run --manifest-path omnivm-omega/Cargo.toml -- executar --guest guests/fib.bin
cargo run --manifest-path omnivm-omega/Cargo.toml -- executar --guest guests/riscv_hello.bin --arquitetura riscv64
```

## Estado honesto

| Recurso | Situação |
|---|---|
| Detector de hospedeiro | ✅ real (/proc, /dev/kvm aberto ou não) |
| Configuração e estados de VM | ✅ testado |
| Planner por motor funcional | ✅ testado |
| Execução de guest Ω64/RISC-V | ✅ pelo HYPEREMU (JIT/emulação) |
| Hipervisor KVM | ✅ via HYPEREMU onde /dev/kvm abre |
| WHPX / HVF | ⏳ contrato, sem implementação |
| Boot de SO convidado completo | ⏳ fase seguinte |

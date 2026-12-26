# Benchmarks medidos em 2026-12-25 (máquina da Muse, x86_64)

## v2.0 × OMNIVM — Ω-JIT contra interpretador (mesma rodada dos testes)

| Motor | Loop | Instruções | MIPS |
|---|---|---:|---:|
| Interpretador Ω64 | ADD + DEC + JNZ | 150.000.004 | 194,1 |
| Ω-JIT adaptativo (nativo x86_64) | ADD + DEC + JNZ | 150.000.004 | 1.801,5 |

**Ω-JIT ≈ 9,3x o interpretador** no mesmo loop. Rodadas repetidas
variam com o limite de CPU da máquina (545–1.870 MIPS observados);
a razão JIT/interpretador se mantém na mesma ordem.

## Histórico v1.0

| Emulador | MIPS |
|---|---:|
| ΩEMU antecessor (Python) | 0,996 |
| Ω HYPEREMU v1.0 interpretador (C) | 229,91 |

Não é comparação com o QEMU oficial: guest Ω64 próprio contra
x86/ARM/RISC-V do QEMU tornaria o número mentiroso.

## v3.0 — Ω-JIT ARM64 no Moto G9 Play (Nó A Andronix, 2026-12-25)

| Motor no G9 Play | Loop | Instruções | MIPS |
|---|---|---:|---:|
| Interpretador Ω64 | ADD + DEC + JNZ | 150.000.004 | 60,81 |
| Ω-JIT ARM64 nativo | ADD + DEC + JNZ | 150.000.004 | 673,57 |

**11,1x mais rápido no próprio aparelho**, com Fibonacci(50) e
multicore 1.000.000 exatos com o JIT ligado.

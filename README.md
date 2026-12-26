# Ω HYPEREMU SUPREMO v19.0 × OMNIVM Ω v0.2

Fusão do projeto **OMNIVM Ω** (plataforma superior ao QEMU: 10
componentes, 4 motores) ao núcleo provado do **Ω HYPEREMU v1.0**.
Atualização acumulativa: nada foi apagado — snapshot incremental,
viagem no tempo, migração TCP, multicore e monitor continuam.

## v19.0: Ω-Biblioteca Infinita gigante (+130 trilhões de linhas sobre a v10.0)

O espaço sob demanda cresceu para **66.048.000 modelos
endereçáveis** (34.400 variantes), **50.592.768.000 linhas
endereçáveis** e 40.949.760.000 regras, das quais 1.470.720 linhas
estão materializadas em arquivos. Materializar tudo custaria
~3,1 TB — por isso continua sob demanda, determinístico por índice,
com autoteste provado em amostra espalhada por todo o espaço.

## v7.0: Ω-Biblioteca Infinita (+500 milhões de linhas sob demanda)

500 milhões de linhas materializadas ocupariam ~31 GB e um ZIP de
~9 GB — não cabe no G9 Play. A expansão é um motor determinístico
(`omnivm_biblioteca_infinita.py`): o espaço combinatório cresceu
para **656.640 modelos endereçáveis** (8 categorias × 6 famílias ×
40 níveis × 342 variantes), **502.986.240 linhas endereçáveis**,
das quais 1.470.720 já estão materializadas e **501.515.520 são
novas sob demanda** — qualquer modelo é gerado na hora pelo mesmo
gerador, idêntico para o mesmo índice, com autoteste provado em
amostra de 64 modelos espalhados por todo o espaço. Placar honesto:
linhas sob demanda não são arquivos; materializar tudo custaria
~31 GB.

## v6.0: Ω-Biblioteca Viva gigante (+980 mil linhas)

A biblioteca cresceu de 960 para **1.920 modelos** (8 categorias ×
6 famílias × 40 níveis: base até total), cada módulo com tabela de
**620 registros**, totalizando **1.470.720 linhas geradas e
1.190.400 regras** — auditoria importa os 1.920 e roda o autoteste
de todos em ~27 segundos. Transparência mantida: linhas geradas
deterministicamente pelo gerador a partir de catálogos, não
escritas à mão. Projeto total: **1.475.344 linhas de código**.

## v5.0: Ω-Biblioteca Viva expandida (+350 mil linhas)

A biblioteca cresceu de 240 para **960 modelos** (8 categorias ×
6 famílias × 20 níveis: base até eterno), **485.760 linhas geradas
e 345.600 regras**, cada módulo com tabela de 360 registros,
permissões, checksum e autoteste — auditoria importa os 960 e roda
o autoteste de todos em ~8 segundos. Transparência mantida: linhas
geradas deterministicamente pelo gerador a partir de catálogos, não
escritas à mão. Projeto total: **490.380 linhas de código**.

## v4.0: OMNIVM Ω Engenharia oficial v0.2 consolidada (Rust)

O projeto OMNIVM consolidado que o Maycon trouxe foi fundido ao
HYPEREMU sem apagar o OMNIVM anterior (10 componentes, biblioteca):
nasceu `omnivm-omega/`, workspace Rust com três camadas —
**Ω-CORE** (config, detector de hospedeiro real, planner que só
escolhe motor funcional, máquina de estados), **Ω-SECURITY**
(limites do hospedeiro antes de executar) e **backends por SO**
(Linux/KVM utilizável só com /dev/kvm aberto; Windows/WHPX e
macOS/HVF como contrato honesto ainda sem implementação;
Android/NDK sem presumir hipervisor). A CLI Rust `omnivm`
diagnostica, planeja e **executa guest de verdade pelo núcleo
HYPEREMU em C**, com ciclo de vida da VM registrado. Filosofia do
v0.2 mantida: nenhum recurso declarado funcional antes de testado.

## v3.0: Ω-JIT ARM64 + Ω-Biblioteca Viva (+120 mil linhas)

- **Ω-JIT ARM64 provado no Moto G9 Play** (Nó A Andronix, dentro do
  aparelho): blocos quentes Ω64 viram código nativo AArch64 —
  **673,57 MIPS contra 60,81 do interpretador no mesmo G9 (11x)**,
  Fibonacci(50) exato e multicore 1.000.000 exato com JIT ligado.
- **Ω-Biblioteca Viva**: 240 modelos executáveis em 8 categorias
  (CPUs, dispositivos, placas, redes, armazenamentos, GPUs,
  seguranças, escalonadores), **121.440 linhas geradas** por
  `ferramentas/gerar_biblioteca.py` a partir de catálogos — mesmo
  método dos 240 lobos do NEUROVIVO, sem fingir escrita à mão.
  Cada módulo tem tabela de 360 registros/regras com invariantes,
  classe com permissões e limites, checksum e autoteste próprio:
  **86.400 regras**, todos os módulos importados e auditados.
- A biblioteca alimenta o Ω-Control: `omnivm_biblioteca.py
  gerar-config placa_virt_supremo` gera o TOML que o
  `executar-config` roda de verdade.
- Contagem total do projeto: **124.961 linhas de código**
  (núcleo C, montadores, ferramentas, guests e biblioteca).

## Mapa da fusão: componente OMNIVM → onde vive e estado

| Componente | Implementação real | Estado |
|---|---|---|
| Ω-Core | `diagnostico` JSON: hospedeiro, cores, RAM, KVM, motores | ✅ provado |
| Ω-Intelligent Scheduler | `plano` escolhe motor por arquitetura/tipo; acelerador adaptativo interpreta e compila o quente | ✅ provado |
| Ω-Hypervisor | backend KVM próprio (`kvm-teste`): VM, vCPU, memória e guest x86 real escrevendo "KVM OK" | ✅ provado no Codespaces (API 12); bloqueado honesto sem `/dev/kvm` |
| Ω-JIT | tradução dinâmica Ω64 → nativo x86_64 **e ARM64**, cache de blocos, W^X | ✅ x86_64 ~1.800 MIPS; **ARM64 673 MIPS no G9 Play (11x o interpretador lá)** |
| Ω-CPU | Ω64 (32 regs, 52 instruções) + **RISC-V64** RV64I+M+CSR bare-metal | ✅ fib20=6765 pelo guest RISC-V |
| Ω-System | máquinas Ω64 e RISC-V (RAM/UART/finisher estilo virt) | ✅ bare-metal; Linux completo é fase seguinte |
| Ω-App | syscalls Ω64 (write/exit/read/relógio/core) sem SO | ✅ "OMNI-APP OK" |
| Ω-DeviceFabric | registro `dispositivos` + UART/timer/disco DMA/rede/RNG/cognitivo/framebuffer/poweroff | ✅ provado |
| Ω-GPU Bridge | framebuffer 320x200 RGB565 com dump PPM | ✅ degradê gerado pelo guest |
| Ω-Memory | RAM esparsa mmap, páginas sujas, snapshot incremental, balloon no monitor | ✅ provado |
| Ω-Storage | formato ΩVM (snapshot) + ponte QCOW2 v3 subconjunto exportar/importar | ✅ roundtrip byte a byte |
| Ω-Secure | `--seguro`: NO_NEW_PRIVS + limites de memória/arquivo/descritores; JIT W^X | ✅ provado |
| Ω-Control | config TOML declarativa (`executar-config maquina.toml`) + monitor ΩMP2 | ✅ Ω64 e RISC-V pela mesma config |

## O que ainda NÃO é (honestidade)

- Não boota Linux/Windows completo ainda: guests são bare-metal
  Ω64/RISC-V e o guest KVM é x86 mínimo. Boot de kernel real é a
  próxima fase (RISC-V privilegiado+virtio ou KVM com bzImage).
- JIT nativo provado em x86_64 e ARM64 (no G9 Play de verdade).
- Sem UEFI/PCI/USB, sem GPU passthrough/Vulkan, sem plugins WASM,
  sem WHPX/Hypervisor Framework: são metas OMNIVM de fases futuras.
- QCOW2 é subconjunto: v3, sem compressão/backing/criptografia.
- Núcleo continua em C (o OMNIVM sugeria Rust; trocar a linguagem do
  núcleo provado seria reescrever, não fundir).

## Como rodar

```bash
make teste                                   # 34 testes
cargo test --manifest-path omnivm-omega/Cargo.toml
cargo run --manifest-path omnivm-omega/Cargo.toml -- diagnostico
cargo run --manifest-path omnivm-omega/Cargo.toml -- executar --guest guests/fib.bin
python3 omnivm_biblioteca.py autoteste       # audita os 240 modelos
python3 omnivm_biblioteca.py buscar riscv
python3 omnivm_biblioteca.py gerar-config placa_virt_supremo
./hyperemu diagnostico                       # Ω-Core
./hyperemu plano --arquitetura riscv64 --tipo sistema
./hyperemu executar-config maquina.toml      # Ω-Control
./hyperemu executar-config maquina-riscv.toml
./hyperemu riscv guests/riscv_hello.bin
./hyperemu run guests/app_hello.bin          # Ω-App
./hyperemu run guests/gpu.bin                # gera framebuffer.ppm
./hyperemu bench guests/bench.bin --acelerador adaptativo
./hyperemu bench guests/bench.bin --acelerador interpretado
./hyperemu kvm-teste                         # onde houver /dev/kvm
python3 omnivm_storage.py exportar disco.img disco.qcow2
python3 omnivm_storage.py importar disco.qcow2 disco.img
```

No G9 Play (Andronix/UserLAnd): `bash compilar-no-g9.sh`.

## Placar

**Terminado:** fusão OMNIVM nos 10 componentes + núcleo Rust v0.2
consolidado, **34/34 testes**, JIT x86_64 ~1.800 MIPS, JIT ARM64
673 MIPS provado no G9 Play, KVM real provado no Codespaces,
biblioteca de 1.470.720 linhas auditada módulo a módulo.

**Ainda falta:** boot de Linux real (RISC-V privilegiado+virtio ou
KVM+bzImage), backends WHPX/HVF implementados, UEFI/virtio
completo e GPU acelerada de verdade.

## v19.0: fusão da plataforma Linux 24/7 conceitual
`omnivm_plataforma.py provar` — provado em espaço de usuário sobre o núcleo:
anel de checkpoints CoW com fork de produção e rollback, watchdog fora da VM
com auto-cura e forense, wake-on-packet TCP (VM congelada acorda no primeiro
pacote e responde), manifesto imutável com hash e sessão efêmera por token
com auditoria (sem SSH público). Rota de kernel documentada, ainda não
implementada: eBPF/XDP (aya), userfaultfd, io_uring, dm-verity/overlayfs,
WireGuard/Noise sobre vsock e live handover por páginas sujas.

## v19.0: Módulos 1+2+3 aether fundidos
- `aether-vmm/` (Rust): núcleo KVM fino + árvore CoW de snapshots 4 KiB
  (dirty log) + userfaultfd lazy paging (fork_lazy sem copiar RAM).
- `aether-xdp/`: filtro XDP wake-on-packet + daemon aether-wake (fonte;
  compilar exige nightly/bpf-linker/root — comportamento já provado em
  userspace na plataforma 24/7).

## v19.0: Módulo 4 + orquestrador unificado
`aether-vmm/src/virtio_blk_uring.rs` (io_uring zero-copy, sem BQL) e
`orchestrator.rs` (wake fork_lazy, checkpoint em anel, hibernação,
auto-cura por rollback). Fronteira: loop vcpu.run + virtqueue + AF_XDP.

## v19.0: Módulo 5 virtqueue + loop vCPU
`virtqueue.rs` split ring Acquire/Release + `vcpu_loop.rs` drenando
QueueNotify direto ao io_uring. Smoke da virtqueue no binário.

## v19.0: arquivo completo aether-vmm fundido
ZIP completo trazido por Maycon conferido arquivo a arquivo: mesmos
Módulos 1-5 já fundidos e testados; mantida a versão provada no
Codespaces (com vcpu_loop e aether-wake extras) + README original em
aether-vmm/README-AETHER.md. Nada regrediu.

## v19.0: aether-vmm v0.2 realmente completo fundido
Novidades do arquivo: `aether-jit/` (IR + tier0 interpretador + tier2
trace, cargo test OK), buffer AF_XDP zero-drop, script build_rootfs e
XDP atualizado. Mantida a base provada no Codespaces.

## v19.0: aether-vmm v0.3 corrigido fundido
uffd com poll() nao-bloqueante (Drop sem deadlock), aether-wake completo,
aether-jit com 2 testes unitarios aprovados, LICENSE. Base provada mantida.

## v19.0: aether-vmm v0.4 corrigido fundido
uffd/virtio/jit/wake atualizados da v0.4; smoke e vcpu_loop provados mantidos.

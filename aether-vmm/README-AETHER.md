# Aether VMM (v0.3)

Arquitetura modular em Rust para superar o QEMU e servidores Linux 24/7 tradicionais:

- `aether-vmm/src/cow_mem.rs`: árvore de snapshots Copy-on-Write em páginas de 4 KiB (`KVM_GET_DIRTY_LOG`).
- `aether-vmm/src/uffd_pager.rs`: fork/wake sob demanda via `userfaultfd` com `poll()` não-bloqueante (sem deadlock no `Drop`).
- `aether-vmm/src/virtio_blk_uring.rs`: disco assíncrono zero-copy sobre `io_uring`.
- `aether-vmm/src/virtqueue.rs`: VirtIO Split Virtqueue com barreiras `Acquire`/`Release`.
- `aether-vmm/src/orchestrator.rs`: ciclo 24/7 com wake, checkpoint em anel, hibernação e auto-cura.
- `aether-xdp/`: filtro eBPF/XDP (`XskMap` + `RingBuf`) + daemon userspace `aether-wake` com buffer `AF_XDP`.
- `aether-jit/`: motor multi-tier RV64I (Tier 0 interpretador → Tier 2 otimizador de traces + stub x86_64) com testes unitários.
- `scripts/build_rootfs.sh`: gerador da imagem `images/api-rootfs.img` (Alpine minirootfs em ext4).

## Comandos exatos (a partir da raiz do repositório)

```bash
# 1. Testes do motor JIT multi-tier
cargo test --manifest-path aether-jit/Cargo.toml

# 2. Build do núcleo VMM
cargo build --manifest-path aether-vmm/Cargo.toml --release

# 3. Build do programa eBPF/XDP (exige llvm, clang, nightly + rust-src + bpf-linker)
cargo +nightly build   --manifest-path aether-xdp/aether-xdp-ebpf/Cargo.toml   --target bpfel-unknown-none   -Z build-std=core   --release

# 4. Build do daemon userspace aether-wake
cargo build --manifest-path aether-xdp/aether-wake/Cargo.toml --release
```

## Preparação do host Linux (Ubuntu/Debian)

```bash
sudo apt-get update
sudo apt-get install -y llvm clang libelf-dev libclang-dev pkg-config build-essential iproute2
sudo sysctl -w vm.unprivileged_userfaultfd=1
./scripts/build_rootfs.sh
```

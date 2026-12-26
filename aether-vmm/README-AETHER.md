# Aether VMM (v0.1)

Arquitetura modular em Rust para superar o QEMU e servidores Linux 24/7 tradicionais:

- `aether-vmm/src/cow_mem.rs`: árvore de snapshots Copy-on-Write em páginas de 4 KiB (`KVM_GET_DIRTY_LOG`).
- `aether-vmm/src/uffd_pager.rs`: fork/wake sob demanda via `userfaultfd` (lazy paging).
- `aether-vmm/src/virtio_blk_uring.rs`: disco assíncrono zero-copy sobre `io_uring`.
- `aether-vmm/src/virtqueue.rs`: VirtIO Split Virtqueue com barreiras Acquire/Release.
- `aether-vmm/src/orchestrator.rs`: ciclo 24/7 com wake, checkpoint em anel, hibernação e auto-cura.
- `aether-xdp/`: filtro eBPF/XDP + `RingBuf` para wake-on-packet em kernel.

## Como compilar em host Linux com KVM (kernel 6.x)

1. Ative `userfaultfd` (para execução sem root durante desenvolvimento):
   ```bash
   sudo sysctl -w vm.unprivileged_userfaultfd=1
   ```
2. Compile e execute o núcleo VMM:
   ```bash
   cd aether-vmm && cargo run --release
   ```
3. Compile o programa eBPF/XDP:
   ```bash
   cd aether-xdp && cargo +nightly build -p aether-xdp-ebpf --target bpfel-unknown-none -Z build-std=core --release
   ```

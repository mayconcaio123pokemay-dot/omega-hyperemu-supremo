# Módulo 3 — Proxy eBPF/XDP Wake-on-Packet 24/7 (fundido ao HYPEREMU v13)
Fonte completa do filtro XDP + daemon aether-wake trazida por Maycon.
Compilar exige nightly + bpf-linker + root/CAP_BPF no host; não compilado
nesta entrega (sem toolchain BPF aqui). O comportamento wake-on-packet já
está provado em userspace em ../omnivm_plataforma.py. v0.1 descarta o 1º
SYN (retry TCP encontra VM RUNNING); v0.2 = XDP_REDIRECT/AF_XDP zero-drop.

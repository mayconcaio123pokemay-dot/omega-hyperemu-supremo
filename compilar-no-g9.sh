#!/bin/sh
# Roda dentro do Debian do Andronix (Nó A) ou do UserLAnd (Nó B) no G9 Play.
set -e
cd "$(dirname "$0")"
if command -v gcc >/dev/null 2>&1; then CC=gcc;
elif command -v clang >/dev/null 2>&1; then CC=clang;
else echo "Sem gcc/clang: instale com: sudo apt install -y gcc python3"; exit 1; fi
echo "Compilando com $CC..."
$CC -O3 -march=native -Wall -Wextra -pthread -o hyperemu hyperemu.c
for g in hello fib multicore disco dispositivos bench app_hello gpu; do
  python3 montador.py guests/$g.o64asm guests/$g.bin
done
echo "--- prova no aparelho ---"
./hyperemu run guests/hello.bin
./hyperemu run guests/fib.bin
./hyperemu run guests/multicore.bin --cores 4
python3 riscv_montador.py guests/riscv_hello.rvasm guests/riscv_hello.bin
./hyperemu diagnostico
./hyperemu riscv guests/riscv_hello.bin
./hyperemu run guests/app_hello.bin
./hyperemu bench guests/bench.bin

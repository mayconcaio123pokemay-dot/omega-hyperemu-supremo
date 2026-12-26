#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Benchmark honesto: Ω HYPEREMU × OMNIVM (C + Ω-JIT) contra o ΩEMU (Python).

Mesma ideia de loop nos dois (decrementar e pular / somar, decrementar e
pular). Não compara com o QEMU oficial: guest diferente (Ω64 próprio contra
x86/ARM/RISC-V do QEMU) tornaria o número mentiroso.
"""
import importlib.util
import json
import re
import subprocess
import sys
import tempfile
from pathlib import Path

PASTA = Path(__file__).resolve().parent
ANTIGO = PASTA.parent / "cerebro-linux-vm-50k" / "fase3-hibrido" / "omega_emu.py"


def bench_antigo():
    spec = importlib.util.spec_from_file_location("omega_emu", ANTIGO)
    modulo = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(modulo)
    with tempfile.TemporaryDirectory() as tmp:
        emu = modulo.OmegaEMU(disco=Path(tmp) / "disco.img", acelerador="bloco")
        fonte = """
            MOV R1, 2000000
        loop:
            DEC R1
            JNZ loop
            HALT
        """
        codigo, _ = modulo.montar(fonte)
        emu.ram.carregar(0, codigo)
        resultado = emu.executar(max_instrucoes=10_000_000)
    return resultado["mips"], resultado["instrucoes"]


def bench_novo():
    with tempfile.TemporaryDirectory() as tmp:
        binario = Path(tmp) / "hyperemu"
        subprocess.run(["gcc", "-O3", "-march=native", "-pthread", "-o",
                        str(binario), str(PASTA / "hyperemu.c")],
                       check=True, capture_output=True)
        guest = Path(tmp) / "bench.bin"
        subprocess.run([sys.executable, str(PASTA / "montador.py"),
                        str(PASTA / "guests" / "bench.o64asm"), str(guest)],
                       check=True, capture_output=True)
        saida = subprocess.run([str(binario), "bench", str(guest),
                                "--disk", str(Path(tmp) / "disco.img")],
                               check=True, capture_output=True, text=True).stdout
    mips = float(re.search(r"MIPS=([\d.]+)", saida).group(1))
    instrucoes = int(re.search(r"instrucoes=(\d+)", saida).group(1))
    return mips, instrucoes


def main():
    mips_antigo, instr_antigo = bench_antigo()
    mips_novo, instr_novo = bench_novo()
    razao = mips_novo / mips_antigo if mips_antigo else 0
    resultado = {
        "omegaemu_python_mips": mips_antigo,
        "omegaemu_python_instrucoes": instr_antigo,
        "hyperemu_c_mips": mips_novo,
        "hyperemu_c_instrucoes": instr_novo,
        "razao_velocidade": round(razao, 1),
    }
    print(json.dumps(resultado, ensure_ascii=False, indent=2))
    print(f"\nΩ HYPEREMU é {razao:.1f}x mais rápido que o ΩEMU em Python "
          f"neste loop, nesta máquina.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

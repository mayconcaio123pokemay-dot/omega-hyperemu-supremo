#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Testes automatizados do Ω HYPEREMU × OMNIVM: compila, monta e prova tudo."""
import re
import socket
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

PASTA = Path(__file__).resolve().parent
resultados = []


def registrar(nome, ok, detalhe=""):
    resultados.append(ok)
    print(f"{'OK ' if ok else 'FALHOU'} {nome} {detalhe}")


def rodar(comando, entrada=None, timeout=60, env_extra=None):
    import os
    env = dict(os.environ)
    if env_extra:
        env.update(env_extra)
    return subprocess.run(comando, input=entrada, capture_output=True,
                          text=True, timeout=timeout, cwd=PASTA, env=env)


def main():
    tmp = Path(tempfile.mkdtemp(prefix="hyperemu-testes-"))
    binario = tmp / "hyperemu"
    disco = tmp / "disco.img"
    comp = rodar(["gcc", "-O3", "-march=native", "-Wall", "-Wextra",
                  "-pthread", "-o", str(binario), "hyperemu.c"])
    registrar("compila sem erro", comp.returncode == 0, comp.stderr.strip()[:200])

    guests = {}
    for nome in ("hello", "fib", "multicore", "disco", "dispositivos", "bench", "app_hello", "gpu"):
        destino = tmp / f"{nome}.bin"
        r = rodar([sys.executable, "montador.py", f"guests/{nome}.o64asm", str(destino)])
        guests[nome] = destino
        registrar(f"monta {nome}", r.returncode == 0 and destino.exists())

    def executar(guest, *extras):
        return rodar([str(binario), "run", str(guests[guest]),
                      "--disk", str(disco), *extras])

    r = executar("hello")
    registrar("hello pela UART", "HYPEREMU OK" in r.stdout)
    r = executar("fib")
    registrar("fibonacci 50 exato", "FIB50=12586269025" in r.stdout)
    r = executar("multicore", "--cores", "4")
    registrar("multicore 4x250000 atômico", "MULTICORE 1000000 OK" in r.stdout)
    r = executar("disco")
    registrar("disco DMA grava/lê/confere", "DISCO DMA OK" in r.stdout)
    r = executar("dispositivos")
    registrar("rede+cognitivo+RNG+relógio", "DISPOSITIVOS OK" in r.stdout)

    snap = tmp / "meio.ohyp"
    r1 = rodar([str(binario), "run", str(guests["fib"]), "--disk", str(disco),
                "--max", "100", "--snapshot-out", str(snap)])
    r2 = rodar([str(binario), "run", "--disk", str(disco),
                "--snapshot-in", str(snap)])
    registrar("snapshot no meio e continua",
              snap.exists() and "12586269025" in r2.stdout and "FIB50=" not in r2.stdout)

    entrada = (f"cont 30\nsnapshot-save {tmp}/s1.ohyp\ncont 20\n"
               f"snapshot-inc {tmp}/s2.ohyp\nrewind 10\ncont\nserial\nquit\n")
    r = rodar([str(binario), "monitor", str(guests["hello"]),
               "--disk", str(disco)], entrada=entrada)
    registrar("monitor+snapshot incremental+viagem no tempo",
              '"rebobinado":true' in r.stdout and
              '"saida":"HYPEREMU OK\\n"' in r.stdout and
              (tmp / "s2.ohyp").stat().st_size < (tmp / "s1.ohyp").stat().st_size)

    # migração viva entre dois processos (simula Nó A -> Nó B)
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        porta = s.getsockname()[1]
    receptor = subprocess.Popen(
        [str(binario), "migrar-receber", "--porta", str(porta),
         "--disk", str(tmp / "disco-b.img")],
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, cwd=PASTA)
    time.sleep(0.6)
    emissor = rodar([str(binario), "migrar-enviar", str(guests["fib"]),
                     "--host", "127.0.0.1", "--porta", str(porta),
                     "--apos", "100", "--disk", str(disco)])
    saida_receptor, _ = receptor.communicate(timeout=30)
    registrar("migração viva continua no outro nó",
              "MIGRADO" in emissor.stdout and "RECEBIDO" in saida_receptor
              and "12586269025" in saida_receptor)

    # ---- fusão OMNIVM v2.0 ----
    r = executar("app_hello")
    registrar("Ω-App syscalls sem SO", "OMNI-APP OK" in r.stdout)
    ppm = PASTA / "framebuffer.ppm"
    if ppm.exists():
        ppm.unlink()
    r = executar("gpu")
    registrar("Ω-GPU framebuffer PPM 320x200",
              ppm.exists() and ppm.stat().st_size == 192015
              and ppm.read_bytes()[:2] == b"P6")
    if ppm.exists():
        ppm.unlink()
    riscv_bin = tmp / "riscv_hello.bin"
    r = rodar([sys.executable, "riscv_montador.py", "guests/riscv_hello.rvasm", str(riscv_bin)])
    r2 = rodar([str(binario), "riscv", str(riscv_bin)])
    registrar("Ω-CPU RISC-V64 fib20", r.returncode == 0 and "RISCV64 FIB20=6765" in r2.stdout)
    r = rodar([str(binario), "diagnostico"])
    registrar("Ω-Core diagnóstico", "Ω-Core" in r.stdout and "motores" in r.stdout)
    r = rodar([str(binario), "plano", "--arquitetura", "riscv64", "--tipo", "sistema"])
    registrar("Ω-Scheduler escolhe motor", "Ω-CPU RISC-V64" in r.stdout)
    r = rodar([str(binario), "dispositivos"])
    registrar("Ω-DeviceFabric registro", "framebuffer-gpu" in r.stdout)
    r = rodar([str(binario), "kvm-teste"])
    registrar("Ω-Hypervisor KVM prova ou bloqueio honesto",
              (r.returncode == 0 and "KVM OK" in r.stdout)
              or (r.returncode == 3 and "bloqueado" in r.stdout),
              f"(rc={r.returncode})")
    config = tmp / "maquina.toml"
    config.write_text(f'nome = "teste"\narquitetura = "omega64"\n'
                      f'guest = "{guests["fib"]}"\ndisco = "{disco}"\n'
                      f'cores = 1\nram_mb = 256\nacelerador = "adaptativo"\n')
    r = rodar([str(binario), "executar-config", str(config)])
    registrar("Ω-Control config TOML", "FIB50=12586269025" in r.stdout)
    r = rodar([str(binario), "run", str(guests["hello"]), "--seguro",
               "--disk", str(disco)])
    registrar("Ω-Secure limites ativos", "HYPEREMU OK" in r.stdout and "secure" in r.stdout)
    disco_cru = tmp / "storage.img"
    disco_cru.write_bytes(bytes(range(256)) * 400 + b"\0" * 200000)
    qcow = tmp / "storage.qcow2"
    volta = tmp / "volta.img"
    rodar([sys.executable, "omnivm_storage.py", "exportar", str(disco_cru), str(qcow)])
    rodar([sys.executable, "omnivm_storage.py", "importar", str(qcow), str(volta)])
    registrar("Ω-Storage qcow2 roundtrip byte a byte",
              volta.exists() and volta.read_bytes() == disco_cru.read_bytes())
    r = rodar([sys.executable, "omnivm_biblioteca.py", "autoteste"], timeout=120)
    m_bib = re.search(r"modulos=(\d+) linhas=(\d+) regras=(\d+)", r.stdout)
    registrar("Ω-Biblioteca Viva 1920 módulos auditados",
              bool(m_bib) and int(m_bib.group(1)) == 1920
              and int(m_bib.group(2)) >= 1470000,
              f"({m_bib.group(2) if m_bib else '?'} linhas)")
    r = rodar([sys.executable, "omnivm_biblioteca.py", "gerar-config",
               "placa_virt_supremo"])
    config_bib = tmp / "placa.toml"
    config_bib.write_text(r.stdout.replace("guests/riscv_hello.bin",
                                           str(PASTA / "guests" / "riscv_hello.bin")))
    r2 = rodar([str(binario), "executar-config", str(config_bib)])
    registrar("biblioteca gera config que o Ω-Control executa",
              "RISCV64 FIB20=6765" in r2.stdout)
    cargo = shutil.which("cargo") or str(Path.home() / ".cargo" / "bin" / "cargo")
    if Path(cargo).exists():
        r = rodar([cargo, "test", "-q", "--manifest-path",
                   "omnivm-omega/Cargo.toml"], timeout=300)
        registrar("Ω-CORE Rust v0.2 (cargo test)", r.returncode == 0)
        r = rodar([cargo, "run", "-q", "--manifest-path",
                   "omnivm-omega/Cargo.toml", "--", "executar",
                   "--guest", str(guests["fib"]), "--seguro"], timeout=300,
                  env_extra={"HYPEREMU_BIN": str(binario)})
        registrar("CLI Rust executa guest pelo HYPEREMU",
                  "FIB50=12586269025" in r.stdout and "Ω-JIT" in r.stdout)
        r = rodar([cargo, "run", "-q", "--manifest-path",
                   "omnivm-omega/Cargo.toml", "--", "plano",
                   "--arquitetura", "x86_64"], timeout=120)
        registrar("planner Rust não finge hipervisor sem KVM",
                  r.returncode in (0, 3) and ("pronto" in r.stdout or "bloqueado" in r.stdout))
    else:
        registrar("Ω-CORE Rust v0.2 (cargo test)", False, "(cargo ausente)")
    r = rodar([str(binario), "monitor", str(guests["hello"]), "--disk", str(disco)],
              entrada="balloon 1\nstatus\nquit\n")
    r_inf = rodar([sys.executable, "omnivm_biblioteca_infinita.py", "provar"],
                     timeout=60)
    registrar("Ω-Biblioteca Infinita +130 trilhões de linhas sob demanda (v11.0)",
              "PROVA OK" in r_inf.stdout and r_inf.returncode == 0,
              r_inf.stdout.strip().splitlines()[-1] if r_inf.stdout else "")
    registrar("Ω-Memory balloon no monitor", '"balloon_mb":1' in r.stdout)
    r_plat = rodar([sys.executable, "omnivm_plataforma.py", "provar"], timeout=120,
                   env_extra={"HYPEREMU_BIN": str(binario)})
    registrar("Ω-Plataforma 24/7 CoW+watchdog+wake-on-packet (v12.0)",
              "PLATAFORMA 24/7 OK" in r_plat.stdout and r_plat.returncode == 0)
    r_interp = rodar([str(binario), "bench", str(guests["bench"]),
                      "--acelerador", "interpretado", "--disk", str(disco)], timeout=120)
    m_interp = float(re.search(r"MIPS=([\d.]+)", r_interp.stdout).group(1))

    r = rodar([str(binario), "bench", str(guests["bench"]),
               "--disk", str(disco)], timeout=120)
    m = re.search(r"MIPS=([\d.]+)", r.stdout)
    mips = float(m.group(1)) if m else 0
    registrar("Ω-JIT benchmark 150M (adaptativo vs interpretado)",
              mips > 30 and mips > 2 * m_interp and "jit_blocos=" in r.stdout
              and "jit_blocos=0" not in r.stdout,
              f"(JIT {mips:.1f} MIPS vs interpretado {m_interp:.1f})")

    print(f"\n{sum(resultados)}/{len(resultados)} testes aprovados")
    return 0 if all(resultados) else 1


if __name__ == "__main__":
    raise SystemExit(main())

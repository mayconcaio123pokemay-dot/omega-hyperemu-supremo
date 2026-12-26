#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Ω-Biblioteca Viva: carrega, audita e usa os modelos gerados.

Comandos:
  listar [categoria]        lista os modelos
  buscar <termo>            procura por nome/família/categoria
  info <modulo>             resumo de um modelo
  autoteste                 importa todos e roda o autoteste de cada um
  gerar-config <placa>      gera maquina.toml a partir de um modelo de placa
"""
import importlib
import json
import sys
from pathlib import Path

RAIZ = Path(__file__).resolve().parent
sys.path.insert(0, str(RAIZ))


def indice():
    caminho = RAIZ / "biblioteca" / "indice.json"
    if not caminho.exists():
        raise SystemExit("biblioteca não gerada: rode ferramentas/gerar_biblioteca.py")
    return json.loads(caminho.read_text(encoding="utf-8"))


def carregar(nome):
    return importlib.import_module(f"biblioteca.{nome}")


def cmd_listar(categoria=None):
    dados = indice()
    for item in dados["modulos"]:
        if categoria and item["categoria"] != categoria:
            continue
        print(f"{item['modulo']:32} {item['categoria']:16} "
              f"{item['familia']:14} {item['nivel']}")
    print(f"total: {len(dados['modulos'])} módulos, "
          f"{dados['total_linhas']} linhas geradas")
    return 0


def cmd_buscar(termo):
    termo = termo.lower()
    achados = [i for i in indice()["modulos"]
               if termo in i["modulo"] or termo in i["categoria"]
               or termo in i["familia"]]
    for item in achados:
        print(f"{item['modulo']:32} {item['categoria']}")
    print(f"{len(achados)} modelo(s) para {termo!r}")
    return 0 if achados else 1


def cmd_info(nome):
    modulo = carregar(nome)
    print(json.dumps(modulo.autoteste(), ensure_ascii=False, indent=1))
    return 0


def cmd_autoteste():
    dados = indice()
    regras = 0
    for item in dados["modulos"]:
        modulo = carregar(item["modulo"])
        resumo = modulo.autoteste()
        assert resumo["nome"] == item["modulo"]
        regras += resumo["regras"]
    print(f"BIBLIOTECA OK modulos={len(dados['modulos'])} "
          f"linhas={dados['total_linhas']} regras={regras}")
    return 0


def cmd_gerar_config(nome):
    modulo = carregar(nome)
    if modulo.CATEGORIA != "placas":
        print(f"{nome} é {modulo.CATEGORIA}, não placa", file=sys.stderr)
        return 1
    arquitetura = "riscv64" if "virt" in modulo.FAMILIA else "omega64"
    guest = ("guests/riscv_hello.bin" if arquitetura == "riscv64"
             else "guests/fib.bin")
    ram_mb = max(64, modulo.CACHE_KB // 4)
    print(f'# gerado pela Ω-Biblioteca Viva a partir de {nome}')
    print(f'nome = "{nome}"')
    print(f'arquitetura = "{arquitetura}"')
    print(f'guest = "{guest}"')
    print('disco = "hyperemu-disco.img"')
    print(f'cores = {min(modulo.UNIDADES, 16)}')
    print(f'ram_mb = {ram_mb}')
    print('acelerador = "adaptativo"')
    return 0


def main(argv):
    if len(argv) < 2:
        print(__doc__)
        return 1
    comando = argv[1]
    if comando == "listar":
        return cmd_listar(argv[2] if len(argv) > 2 else None)
    if comando == "buscar" and len(argv) > 2:
        return cmd_buscar(argv[2])
    if comando == "info" and len(argv) > 2:
        return cmd_info(argv[2])
    if comando == "autoteste":
        return cmd_autoteste()
    if comando == "gerar-config" and len(argv) > 2:
        return cmd_gerar_config(argv[2])
    print(__doc__)
    return 1


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))

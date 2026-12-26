#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Montador RISC-V64 (subconjunto RV64I+M) do Ω-CPU do HYPEREMU × OMNIVM.

Uso: python3 riscv_montador.py guest.rvasm guest.bin
Endereço base do guest: 0x80000000 (igual à máquina virt do QEMU).
"""
import re
import struct
import sys

BASE = 0x80000000
REGS = {f"x{i}": i for i in range(32)}
REGS.update({"zero": 0, "ra": 1, "sp": 2, "gp": 3, "tp": 4,
             "t0": 5, "t1": 6, "t2": 7, "s0": 8, "fp": 8, "s1": 9,
             "a0": 10, "a1": 11, "a2": 12, "a3": 13, "a4": 14, "a5": 15,
             "a6": 16, "a7": 17, "s2": 18, "s3": 19, "s4": 20, "s5": 21,
             "s6": 22, "s7": 23, "s8": 24, "s9": 25, "s10": 26, "s11": 27,
             "t3": 28, "t4": 29, "t5": 30, "t6": 31})


def reg(token):
    token = token.strip().lower()
    if token not in REGS:
        raise ValueError(f"registrador RISC-V inválido: {token}")
    return REGS[token]


def analisar(fonte):
    rotulos, itens, endereco = {}, [], BASE
    for bruta in fonte.splitlines():
        linha = bruta.split(";")[0].split("#")[0].strip()
        while True:
            m = re.match(r"^([A-Za-z_][\w]*):\s*(.*)$", linha)
            if not m:
                break
            rotulos[m.group(1)] = endereco
            linha = m.group(2).strip()
            if not linha:
                break
        if not linha:
            continue
        if linha.startswith(".asciz"):
            texto = linha[len(".asciz"):].strip()
            dados = bytes(texto[1:-1], "utf-8").decode("unicode_escape").encode("latin-1") + b"\0"
            itens.append((endereco, "bytes", dados))
            endereco += len(dados)
            continue
        partes = linha.split(None, 1)
        mnemonico = partes[0].lower()
        operandos = [o.strip() for o in partes[1].split(",")] if len(partes) > 1 else []
        tamanho = 8 if mnemonico == "li" and _li_grande(operandos) else 4
        itens.append((endereco, "instrucao", (mnemonico, operandos)))
        endereco += tamanho
    return itens, rotulos, endereco - BASE


def _valor(token, rotulos=None):
    token = token.strip()
    if rotulos and token in rotulos:
        return rotulos[token]
    return int(token, 0)


def _li_grande(operandos):
    try:
        valor = int(operandos[1], 0)
    except (ValueError, IndexError):
        return True  # rótulo: sempre 2 instruções, tamanho previsível
    return not (-2048 <= valor <= 2047)


def tipo_r(funct7, rs2, rs1, funct3, rd, opcode=0x33):
    return (funct7 << 25) | (rs2 << 20) | (rs1 << 15) | (funct3 << 12) | (rd << 7) | opcode


def tipo_i(imm, rs1, funct3, rd, opcode=0x13):
    return ((imm & 0xFFF) << 20) | (rs1 << 15) | (funct3 << 12) | (rd << 7) | opcode


def tipo_s(imm, rs2, rs1, funct3):
    return (((imm >> 5) & 0x7F) << 25) | (rs2 << 20) | (rs1 << 15) | \
           (funct3 << 12) | ((imm & 0x1F) << 7) | 0x23


def tipo_b(desloc, rs2, rs1, funct3):
    return (((desloc >> 12) & 1) << 31) | (((desloc >> 5) & 0x3F) << 25) | \
           (rs2 << 20) | (rs1 << 15) | (funct3 << 12) | \
           (((desloc >> 1) & 0xF) << 8) | (((desloc >> 11) & 1) << 7) | 0x63


def tipo_u(imm20, rd, opcode):
    return ((imm20 & 0xFFFFF) << 12) | (rd << 7) | opcode


def tipo_j(desloc, rd):
    return (((desloc >> 20) & 1) << 31) | (((desloc >> 1) & 0x3FF) << 21) | \
           (((desloc >> 11) & 1) << 20) | (((desloc >> 12) & 0xFF) << 12) | \
           (rd << 7) | 0x6F


def memoria(token):
    m = re.fullmatch(r"(-?\d+|0x[0-9a-fA-F]+)?\((\w+)\)", token.strip())
    if not m:
        raise ValueError(f"memória inválida: {token}")
    return (int(m.group(1), 0) if m.group(1) else 0), reg(m.group(2))


def codificar(mnemonico, ops, endereco, rotulos):
    """Retorna lista de palavras de 32 bits."""
    r_ops = {"add": (0, 0), "sub": (0x20, 0), "sll": (0, 1), "slt": (0, 2),
             "sltu": (0, 3), "xor": (0, 4), "srl": (0, 5), "sra": (0x20, 5),
             "or": (0, 6), "and": (0, 7), "mul": (1, 0), "mulh": (1, 1),
             "div": (1, 4), "divu": (1, 5), "rem": (1, 6), "remu": (1, 7)}
    i_ops = {"addi": 0, "slti": 2, "sltiu": 3, "xori": 4, "ori": 6, "andi": 7}
    cargas = {"lb": 0, "lh": 1, "lw": 2, "ld": 3, "lbu": 4, "lhu": 5, "lwu": 6}
    guardas = {"sb": 0, "sh": 1, "sw": 2, "sd": 3}
    desvios = {"beq": 0, "bne": 1, "blt": 4, "bge": 5, "bltu": 6, "bgeu": 7}
    if mnemonico == "nop":
        return [tipo_i(0, 0, 0, 0)]
    if mnemonico == "mv":
        return [tipo_i(0, reg(ops[1]), 0, reg(ops[0]))]
    if mnemonico == "li":
        rd, valor = reg(ops[0]), _valor(ops[1], rotulos)
        if -2048 <= valor <= 2047:
            return [tipo_i(valor, 0, 0, rd)]
        alto = (valor + 0x800) >> 12
        baixo = valor - (alto << 12)
        return [tipo_u(alto, rd, 0x37), tipo_i(baixo, rd, 0, rd)]
    if mnemonico in r_ops:
        f7, f3 = r_ops[mnemonico]
        return [tipo_r(f7, reg(ops[2]), reg(ops[1]), f3, reg(ops[0]))]
    if mnemonico in i_ops:
        return [tipo_i(_valor(ops[2], rotulos), reg(ops[1]), i_ops[mnemonico], reg(ops[0]))]
    if mnemonico in ("slli", "srli", "srai"):
        f3 = 1 if mnemonico == "slli" else 5
        imm = _valor(ops[2], rotulos) & 63
        if mnemonico == "srai":
            imm |= 0x400
        return [tipo_i(imm, reg(ops[1]), f3, reg(ops[0]))]
    if mnemonico in cargas:
        desloc, base = memoria(ops[1])
        return [tipo_i(desloc, base, cargas[mnemonico], reg(ops[0]), 0x03)]
    if mnemonico in guardas:
        desloc, base = memoria(ops[1])
        return [tipo_s(desloc, reg(ops[0]), base, guardas[mnemonico])]
    if mnemonico in desvios:
        alvo = _valor(ops[2], rotulos)
        return [tipo_b(alvo - endereco, reg(ops[1]), reg(ops[0]), desvios[mnemonico])]
    if mnemonico in ("beqz", "bnez"):
        alvo = _valor(ops[1], rotulos)
        return [tipo_b(alvo - endereco, 0, reg(ops[0]), 0 if mnemonico == "beqz" else 1)]
    if mnemonico == "jal":
        if len(ops) == 1:
            return [tipo_j(_valor(ops[0], rotulos) - endereco, 0)]
        return [tipo_j(_valor(ops[1], rotulos) - endereco, reg(ops[0]))]
    if mnemonico == "j":
        return [tipo_j(_valor(ops[0], rotulos) - endereco, 0)]
    if mnemonico == "jalr":
        desloc, base = memoria(ops[1]) if "(" in ops[1] else (0, reg(ops[1]))
        return [tipo_i(desloc, base, 0, reg(ops[0]), 0x67)]
    if mnemonico == "ret":
        return [tipo_i(0, 1, 0, 0, 0x67)]
    if mnemonico == "lui":
        return [tipo_u(_valor(ops[1], rotulos), reg(ops[0]), 0x37)]
    if mnemonico == "auipc":
        return [tipo_u(_valor(ops[1], rotulos), reg(ops[0]), 0x17)]
    if mnemonico == "ecall":
        return [0x00000073]
    if mnemonico == "ebreak":
        return [0x00100073]
    if mnemonico == "csrr":
        csr = _valor(ops[1], rotulos)
        return [tipo_i(csr, 0, 2, reg(ops[0]), 0x73)]
    if mnemonico == "csrw":
        csr = _valor(ops[0], rotulos)
        return [tipo_i(csr, reg(ops[1]), 1, 0, 0x73)]
    raise ValueError(f"instrução RISC-V desconhecida: {mnemonico}")


def montar(fonte):
    itens, rotulos, total = analisar(fonte)
    saida = bytearray(total)
    for endereco, tipo, dados in itens:
        pos = endereco - BASE
        if tipo == "bytes":
            saida[pos:pos + len(dados)] = dados
        else:
            mnemonico, ops = dados
            palavras = codificar(mnemonico, ops, endereco, rotulos)
            for i, palavra in enumerate(palavras):
                saida[pos + i * 4:pos + i * 4 + 4] = struct.pack("<I", palavra)
    return bytes(saida), rotulos


def main():
    if len(sys.argv) != 3:
        print("uso: riscv_montador.py entrada.rvasm saida.bin")
        return 1
    with open(sys.argv[1], encoding="utf-8") as f:
        codigo, rotulos = montar(f.read())
    with open(sys.argv[2], "wb") as f:
        f.write(codigo)
    print(f"montado RISC-V64: {len(codigo)} bytes, {len(rotulos)} rótulos -> {sys.argv[2]}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

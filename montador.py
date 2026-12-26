#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Montador Ω64 do Ω HYPEREMU: assembly legível -> binário de 8 bytes/instrução.

Uso: python3 montador.py guest.o64asm guest.bin
"""
import re
import struct
import sys

OPCODES = {
    "NOP": 0, "MOVI": 1, "MOVUI": 2, "MOV": 3, "ADD": 4, "SUB": 5,
    "MUL": 6, "DIV": 7, "MOD": 8, "AND": 9, "OR": 10, "XOR": 11,
    "SHL": 12, "SHR": 13, "SAR": 14, "NOT": 15, "NEG": 16, "INC": 17,
    "DEC": 18, "JMP": 19, "JZ": 20, "JNZ": 21, "JE": 22, "JNE": 23,
    "JLT": 24, "JGE": 25, "JLTU": 26, "JGEU": 27, "CALL": 28, "RET": 29,
    "PUSH": 30, "POP": 31, "LOAD": 32, "LOAD8": 33, "LOAD16": 34,
    "LOAD32": 35, "STORE": 36, "STORE8": 37, "STORE16": 38,
    "STORE32": 39, "ATOMADD": 40, "CAS": 41, "HALT": 42, "EI": 43,
    "DI": 44, "IRET": 45, "FENCE": 46, "CPUID": 47, "CORES": 48,
    "TIME": 49, "RAND": 50, "SYSCALL": 51,
}
ALU = {"ADD", "SUB", "MUL", "DIV", "MOD", "AND", "OR", "XOR", "SHL", "SHR", "SAR"}
SEM_OPERANDO = {"NOP", "RET", "HALT", "EI", "DI", "IRET", "FENCE", "SYSCALL"}
UM_REG = {"INC", "DEC", "PUSH", "POP", "CPUID", "CORES", "TIME", "RAND"}
DOIS_REG = {"MOV", "NOT", "NEG"}
SALTO_UM_REG = {"JZ", "JNZ"}
SALTO_DOIS_REG = {"JE", "JNE", "JLT", "JGE", "JLTU", "JGEU"}
CARGA = {"LOAD", "LOAD8", "LOAD16", "LOAD32"}
GUARDA = {"STORE", "STORE8", "STORE16", "STORE32"}


def eh_reg(token):
    return bool(re.fullmatch(r"[Rr]([0-9]|[12][0-9]|3[01])", token.strip()))


def reg(token):
    if not eh_reg(token):
        raise ValueError(f"registrador inválido: {token}")
    return int(token.strip()[1:])


def numero(token, rotulos):
    token = token.strip()
    if token in rotulos:
        return rotulos[token]
    return int(token, 0)


def memoria(token, rotulos):
    """[Rb+imm], [Rb-imm], [Rb], [endereço] -> (base ou 255, deslocamento)."""
    token = token.strip()
    if not (token.startswith("[") and token.endswith("]")):
        raise ValueError(f"esperado [memória], veio: {token}")
    interno = token[1:-1].strip()
    m = re.fullmatch(r"([Rr]\d+)\s*([+-])\s*(.+)", interno)
    if m:
        desloc = numero(m.group(3), rotulos)
        return reg(m.group(1)), desloc if m.group(2) == "+" else -desloc
    if eh_reg(interno):
        return reg(interno), 0
    return 255, numero(interno, rotulos)


def dividir_operandos(texto):
    partes, atual, profundidade = [], "", 0
    for ch in texto:
        if ch == "[":
            profundidade += 1
        elif ch == "]":
            profundidade -= 1
        if ch == "," and profundidade == 0:
            partes.append(atual.strip())
            atual = ""
        else:
            atual += ch
    if atual.strip():
        partes.append(atual.strip())
    return partes


def analisar(fonte):
    """Primeira passada: itens (endereço, tipo, dados) e rótulos."""
    rotulos, itens, endereco = {}, [], 0
    for numero_linha, bruta in enumerate(fonte.splitlines(), 1):
        linha = bruta.split(";")[0].strip()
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
        if linha.startswith(".org"):
            alvo = int(linha.split()[1], 0)
            if alvo < endereco:
                raise ValueError(f"linha {numero_linha}: .org para trás")
            itens.append((endereco, "zeros", alvo - endereco))
            endereco = alvo
            continue
        if linha.startswith(".asciz"):
            texto = linha[len(".asciz"):].strip()
            dados = bytes(texto[1:-1], "utf-8").decode("unicode_escape").encode("latin-1") + b"\0"
            itens.append((endereco, "bytes", dados))
            endereco += len(dados)
            continue
        if linha.startswith(".bytes"):
            dados = bytes(int(x, 0) & 0xFF for x in linha[len(".bytes"):].split(","))
            itens.append((endereco, "bytes", dados))
            endereco += len(dados)
            continue
        if linha.startswith(".quad"):
            valor = int(linha[len(".quad"):].strip(), 0)
            itens.append((endereco, "bytes", struct.pack("<Q", valor & (2**64 - 1))))
            endereco += 8
            continue
        partes = linha.split(None, 1)
        mnemonico = partes[0].upper()
        operandos = dividir_operandos(partes[1]) if len(partes) > 1 else []
        tamanho = 16 if mnemonico == "LI" else 8
        if mnemonico != "LI" and mnemonico not in OPCODES:
            raise ValueError(f"linha {numero_linha}: instrução desconhecida {mnemonico}")
        itens.append((endereco, "instrucao", (mnemonico, operandos, numero_linha)))
        endereco += tamanho
    return itens, rotulos, endereco


def codificar(op, a, b, c, imm):
    imm32 = ((imm + 2**31) % 2**32) - 2**31
    return struct.pack("<BBBBi", OPCODES[op], a & 0xFF, b & 0xFF, c & 0xFF, imm32)


def montar(fonte):
    itens, rotulos, total = analisar(fonte)
    saida = bytearray(total)
    for endereco, tipo, dados in itens:
        if tipo == "zeros":
            continue
        if tipo == "bytes":
            saida[endereco:endereco + len(dados)] = dados
            continue
        mnemonico, ops, linha = dados
        try:
            if mnemonico == "LI":
                valor = numero(ops[1], rotulos) & (2**64 - 1)
                saida[endereco:endereco + 8] = codificar(
                    "MOVI", reg(ops[0]), 0, 0, valor & 0xFFFFFFFF)
                saida[endereco + 8:endereco + 16] = codificar(
                    "MOVUI", reg(ops[0]), 0, 0, (valor >> 32) & 0xFFFFFFFF)
                continue
            a = b = c = imm = 0
            if mnemonico in SEM_OPERANDO:
                pass
            elif mnemonico in UM_REG:
                a = reg(ops[0])
            elif mnemonico in DOIS_REG:
                a, b = reg(ops[0]), reg(ops[1])
            elif mnemonico in ("MOVI", "MOVUI"):
                a, imm = reg(ops[0]), numero(ops[1], rotulos)
            elif mnemonico in ALU:
                a, b = reg(ops[0]), reg(ops[1])
                if eh_reg(ops[2]):
                    c = reg(ops[2])
                else:
                    c, imm = 255, numero(ops[2], rotulos)
            elif mnemonico in ("JMP", "CALL"):
                imm = numero(ops[0], rotulos)
            elif mnemonico in SALTO_UM_REG:
                a, imm = reg(ops[0]), numero(ops[1], rotulos)
            elif mnemonico in SALTO_DOIS_REG:
                a, b, imm = reg(ops[0]), reg(ops[1]), numero(ops[2], rotulos)
            elif mnemonico in CARGA:
                a = reg(ops[0])
                b, imm = memoria(ops[1], rotulos)
            elif mnemonico in GUARDA:
                b, imm = memoria(ops[0], rotulos)
                a = reg(ops[1])
            elif mnemonico == "ATOMADD":
                a = reg(ops[0])
                b, imm = memoria(ops[1], rotulos)
                c = reg(ops[2])
            elif mnemonico == "CAS":
                a = reg(ops[0])
                b, _ = memoria(ops[1], rotulos)
                c, imm = reg(ops[2]), reg(ops[3])
            else:
                raise ValueError(f"sem codificação para {mnemonico}")
            saida[endereco:endereco + 8] = codificar(mnemonico, a, b, c, imm)
        except Exception as erro:
            raise ValueError(f"linha {linha}: {erro}") from erro
    return bytes(saida), rotulos


def main():
    if len(sys.argv) != 3:
        print("uso: montador.py entrada.o64asm saida.bin")
        return 1
    with open(sys.argv[1], encoding="utf-8") as f:
        codigo, rotulos = montar(f.read())
    with open(sys.argv[2], "wb") as f:
        f.write(codigo)
    print(f"montado: {len(codigo)} bytes, {len(rotulos)} rótulos -> {sys.argv[2]}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

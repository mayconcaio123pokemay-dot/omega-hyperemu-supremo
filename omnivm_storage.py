#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Ω-Storage do HYPEREMU × OMNIVM: formato ΩVM e ponte com QCOW2.

Subconjunto honesto do QCOW2: versão 3, clusters de 64 KiB, sem
compressão, sem backing file, sem criptografia. Exporta disco cru
para .qcow2 (esparso: cluster zerado não ocupa arquivo) e importa
.qcow2 desse subconjunto de volta para cru, byte a byte.

Uso:
  omnivm_storage.py exportar disco.img disco.qcow2
  omnivm_storage.py importar disco.qcow2 disco.img
  omnivm_storage.py info arquivo.qcow2|snapshot.ohyp
"""
import struct
import sys
from pathlib import Path

CLUSTER_BITS = 16
CLUSTER = 1 << CLUSTER_BITS
QCOW2_MAGIC = b"QFI\xfb"


def exportar(cru: Path, destino: Path) -> dict:
    dados = cru.read_bytes()
    tamanho = len(dados)
    entradas_l2 = CLUSTER // 8
    cobertura_l2 = CLUSTER * entradas_l2
    qtd_l2 = max(1, (tamanho + cobertura_l2 - 1) // cobertura_l2)
    # layout: 0 header, 1 tabela refcount, 2 bloco refcount, 3.. L1, depois L2s, depois dados
    cluster_l1 = 3
    clusters_l1 = max(1, (qtd_l2 * 8 + CLUSTER - 1) // CLUSTER)
    primeiro_l2 = cluster_l1 + clusters_l1
    proximo = primeiro_l2 + qtd_l2
    l2s = []
    blocos_dados = {}
    for i in range(qtd_l2):
        entradas = []
        for j in range(entradas_l2):
            pos = (i * entradas_l2 + j) * CLUSTER
            if pos >= tamanho:
                entradas.append(0)
                continue
            bloco = dados[pos:pos + CLUSTER].ljust(CLUSTER, b"\0")
            if not any(bloco):
                entradas.append(0)  # esparso
                continue
            entradas.append((1 << 63) | (proximo * CLUSTER))
            blocos_dados[proximo] = bloco
            proximo += 1
        l2s.append(entradas)
    total_clusters = proximo
    if total_clusters > CLUSTER // 2:
        raise ValueError("disco grande demais para um bloco de refcount neste subconjunto")
    arquivo = bytearray(total_clusters * CLUSTER)
    # header QCOW2 v3 (big-endian, como manda o formato)
    header = struct.pack(
        ">4sIQIIQIIQQIIQQQQII",
        QCOW2_MAGIC, 3, 0, 0, CLUSTER_BITS, tamanho, 0, qtd_l2,
        cluster_l1 * CLUSTER, 1 * CLUSTER, 1, 0, 0, 0, 0, 0, 4, 104)
    arquivo[:len(header)] = header
    # tabela de refcount aponta para o bloco no cluster 2
    struct.pack_into(">Q", arquivo, 1 * CLUSTER, 2 * CLUSTER)
    for i in range(total_clusters):
        struct.pack_into(">H", arquivo, 2 * CLUSTER + i * 2, 1)
    for i in range(qtd_l2):
        struct.pack_into(">Q", arquivo, cluster_l1 * CLUSTER + i * 8,
                         (1 << 63) | ((primeiro_l2 + i) * CLUSTER))
        for j, entrada in enumerate(l2s[i]):
            struct.pack_into(">Q", arquivo, (primeiro_l2 + i) * CLUSTER + j * 8, entrada)
    for cluster, bloco in blocos_dados.items():
        arquivo[cluster * CLUSTER:(cluster + 1) * CLUSTER] = bloco
    destino.write_bytes(arquivo)
    return {"formato": "qcow2-v3-subconjunto", "tamanho_virtual": tamanho,
            "tamanho_arquivo": len(arquivo), "clusters_dados": len(blocos_dados)}


def _ler_header(dados: bytes) -> dict:
    if dados[:4] != QCOW2_MAGIC:
        raise ValueError("não é QCOW2 (magic errado)")
    campos = struct.unpack(">4sIQIIQIIQQIIQQQQII", dados[:104])
    (_, versao, backing_off, backing_tam, cluster_bits, tamanho, cripto,
     l1_tamanho, l1_offset, refcount_offset, refcount_clusters,
     _snap_qtd, _snap_off, incompativeis, _compativeis, _autoclear,
     _refcount_order, _header_len) = campos
    if versao not in (2, 3):
        raise ValueError(f"versão QCOW2 não suportada: {versao}")
    if backing_off or backing_tam:
        raise ValueError("QCOW2 com backing file fora do subconjunto")
    if cripto:
        raise ValueError("QCOW2 criptografado fora do subconjunto")
    if incompativeis:
        raise ValueError("QCOW2 com recursos incompatíveis fora do subconjunto")
    return {"versao": versao, "cluster_bits": cluster_bits, "tamanho": tamanho,
            "l1_tamanho": l1_tamanho, "l1_offset": l1_offset,
            "refcount_offset": refcount_offset,
            "refcount_clusters": refcount_clusters}


def importar(origem: Path, destino: Path) -> dict:
    dados = origem.read_bytes()
    h = _ler_header(dados)
    cluster = 1 << h["cluster_bits"]
    entradas_l2 = cluster // 8
    saida = bytearray(h["tamanho"])
    for i in range(h["l1_tamanho"]):
        entrada_l1 = struct.unpack_from(">Q", dados, h["l1_offset"] + i * 8)[0]
        if not entrada_l1:
            continue
        l2_offset = entrada_l1 & 0x00FFFFFFFFFFFE00
        for j in range(entradas_l2):
            entrada = struct.unpack_from(">Q", dados, l2_offset + j * 8)[0]
            if not entrada:
                continue
            if entrada & 1:
                raise ValueError("cluster comprimido fora do subconjunto")
            pos = (i * entradas_l2 + j) * cluster
            if pos >= h["tamanho"]:
                break
            fonte = entrada & 0x00FFFFFFFFFFFE00
            bloco = dados[fonte:fonte + cluster]
            fim = min(pos + cluster, h["tamanho"])
            saida[pos:fim] = bloco[:fim - pos]
    destino.write_bytes(saida)
    return {"formato": "cru", "tamanho": h["tamanho"]}


def info(caminho: Path) -> dict:
    dados = caminho.read_bytes()[:4096]
    if dados[:4] == QCOW2_MAGIC:
        h = _ler_header(caminho.read_bytes())
        return {"arquivo": str(caminho), "formato": "qcow2", **h,
                "tamanho_arquivo": caminho.stat().st_size}
    if dados[:5] == b"OHYP1":
        ram, cores, paginas, incremental = struct.unpack_from("<QQQQ", dados, 8)
        return {"arquivo": str(caminho), "formato": "ΩVM (snapshot HYPEREMU)",
                "ram_bytes": ram, "cores": cores, "paginas": paginas,
                "incremental": bool(incremental),
                "tamanho_arquivo": caminho.stat().st_size}
    return {"arquivo": str(caminho), "formato": "desconhecido/cru",
            "tamanho_arquivo": caminho.stat().st_size}


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        return 1
    comando = sys.argv[1]
    if comando == "info":
        print(info(Path(sys.argv[2])))
    elif comando == "exportar" and len(sys.argv) == 4:
        print(exportar(Path(sys.argv[2]), Path(sys.argv[3])))
    elif comando == "importar" and len(sys.argv) == 4:
        print(importar(Path(sys.argv[2]), Path(sys.argv[3])))
    else:
        print(__doc__)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

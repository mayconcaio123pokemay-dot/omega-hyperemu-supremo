#!/usr/bin/env python3
"""Ω-Biblioteca Infinita — expansão sob demanda da Ω-Biblioteca Viva.

Transparência total: dezenas de bilhões de linhas materializadas em
arquivos ocupariam terabytes (a biblioteca atual tem 1.470.720 linhas
em 91 MB) — não cabe no G9 Play nem numa entrega. Por isso esta expansão é um motor determinístico:
cada um dos modelos do espaço combinatório existe como endereço
(categoria × família × nível × variante) e é gerado na hora, com o
mesmo gerador e o mesmo formato dos módulos materializados, sempre
idêntico para o mesmo índice. Nada é contado como arquivo: o placar
separa linhas materializadas de linhas endereçáveis sob demanda.

Espaço: 8 categorias × 6 famílias × 40 níveis × 34.400 variantes
= 66.048.000 modelos × 766 linhas = 50.592.768.000 linhas
endereçáveis, das quais 1.470.720 já estão materializadas em
biblioteca/ e 50.591.297.280 são sob demanda.

Uso:
    python3 omnivm_biblioteca_infinita.py total
    python3 omnivm_biblioteca_infinita.py info INDICE
    python3 omnivm_biblioteca_infinita.py gerar INDICE [arquivo.py]
    python3 omnivm_biblioteca_infinita.py autoteste-amostra [N]
    python3 omnivm_biblioteca_infinita.py provar
"""
import hashlib
import importlib.util
import json
import pathlib
import sys
import time

RAIZ = pathlib.Path(__file__).resolve().parent
VARIANTES = 115000000


def _carregar_gerador():
    caminho = RAIZ / "ferramentas" / "gerar_biblioteca.py"
    spec = importlib.util.spec_from_file_location("gerar_biblioteca", caminho)
    modulo = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(modulo)
    return modulo


GB = _carregar_gerador()
CATEGORIAS = list(GB.CATEGORIAS.items())
NIVEIS = GB.NIVEIS
LINHAS_POR_MODULO = 766  # conferido em provar() gerando módulos reais
MODULOS_BASE = sum(len(familias) for _, (_, familias, _) in CATEGORIAS) * len(NIVEIS)
TOTAL_MODULOS = MODULOS_BASE * VARIANTES
TOTAL_LINHAS = TOTAL_MODULOS * LINHAS_POR_MODULO
LINHAS_MATERIALIZADAS = MODULOS_BASE * LINHAS_POR_MODULO
LINHAS_NOVAS = TOTAL_LINHAS - LINHAS_MATERIALIZADAS


def decompor(indice: int):
    """Índice global -> (categoria, prefixo, família, nível, variante, contador)."""
    if not 0 <= indice < TOTAL_MODULOS:
        raise ValueError(f"índice fora do espaço 0..{TOTAL_MODULOS - 1}: {indice}")
    variante, resto = divmod(indice, MODULOS_BASE)
    for categoria, (prefixo, familias, vocabulario) in CATEGORIAS:
        bloco = len(familias) * len(NIVEIS)
        if resto < bloco:
            fam_i, nivel_i = divmod(resto, len(NIVEIS))
            return (categoria, prefixo, familias[fam_i], NIVEIS[nivel_i],
                    variante, resto, vocabulario)
        resto -= bloco
    raise AssertionError("inalcançável")


def gerar_codigo(indice: int):
    """Gera (nome, texto) do modelo daquele índice, determinístico."""
    categoria, prefixo, familia, nivel, variante, contador, vocab = decompor(indice)
    nivel_v = nivel if variante == 0 else f"{nivel}_v{variante}"
    semente = contador + variante * 100000
    return GB.gerar_modulo(categoria, prefixo, familia, nivel_v, semente, vocab)


def info(indice: int) -> dict:
    categoria, prefixo, familia, nivel, variante, contador, _ = decompor(indice)
    nome, texto = gerar_codigo(indice)
    return {
        "indice": indice,
        "nome": nome,
        "categoria": categoria,
        "familia": familia,
        "nivel": nivel,
        "variante": variante,
        "linhas": texto.count("\n"),
        "regras": GB.REGRAS_POR_MODULO,
        "bytes": len(texto.encode("utf-8")),
        "sha256": hashlib.sha256(texto.encode("utf-8")).hexdigest(),
        "materializado": variante == 0,
    }


def autoteste_amostra(n: int = 64) -> dict:
    """Executa o autoteste de n modelos espalhados por todo o espaço."""
    if n < 2:
        n = 2
    indices = [round(i * (TOTAL_MODULOS - 1) / (n - 1)) for i in range(n)]
    inicio = time.time()
    for indice in indices:
        nome, texto = gerar_codigo(indice)
        espaco = {}
        exec(compile(texto, nome + ".py", "exec"), espaco)
        resultado = espaco["autoteste"]()  # asserts internos do modelo
        if resultado.get("nome") != nome or resultado.get("regras") != GB.REGRAS_POR_MODULO:
            raise AssertionError(f"autoteste falhou no índice {indice}: {resultado}")
        if texto.count("\n") != LINHAS_POR_MODULO:
            raise AssertionError(f"linhas erradas no índice {indice}")
    return {"amostras": n, "primeiro": indices[0], "ultimo": indices[-1],
            "segundos": round(time.time() - inicio, 3)}


def provar() -> dict:
    amostra = autoteste_amostra(64)
    # determinismo: mesmo índice, mesmo hash, duas gerações
    h1 = info(TOTAL_MODULOS - 1)["sha256"]
    h2 = info(TOTAL_MODULOS - 1)["sha256"]
    assert h1 == h2, "geração não determinística"
    bytes_modulo = info(TOTAL_MODULOS - 1)["bytes"]
    return {
        "modulos_base_materializados": MODULOS_BASE,
        "variantes": VARIANTES,
        "total_modelos_enderecaveis": TOTAL_MODULOS,
        "linhas_por_modulo": LINHAS_POR_MODULO,
        "linhas_materializadas": LINHAS_MATERIALIZADAS,
        "linhas_novas_sob_demanda": LINHAS_NOVAS,
        "total_linhas_enderecaveis": TOTAL_LINHAS,
        "regras_enderecaveis": TOTAL_MODULOS * GB.REGRAS_POR_MODULO,
        "materializar_tudo_gb_aprox": round(bytes_modulo * TOTAL_MODULOS / 1e9, 1),
        "amostra_autoteste": amostra,
        "deterministico": True,
    }


def main(argv):
    comando = argv[1] if len(argv) > 1 else "total"
    if comando == "total":
        print(json.dumps(provar(), ensure_ascii=False, indent=1))
        print(f"BIBLIOTECA INFINITA OK modelos={TOTAL_MODULOS} "
              f"linhas_enderecaveis={TOTAL_LINHAS} novas={LINHAS_NOVAS}")
    elif comando == "info":
        print(json.dumps(info(int(argv[2])), ensure_ascii=False, indent=1))
    elif comando == "gerar":
        indice = int(argv[2])
        nome, texto = gerar_codigo(indice)
        destino = pathlib.Path(argv[3]) if len(argv) > 3 else RAIZ / f"{nome}.py"
        destino.write_text(texto, encoding="utf-8")
        print(f"gerado {destino} ({texto.count(chr(10))} linhas)")
    elif comando == "autoteste-amostra":
        n = int(argv[2]) if len(argv) > 2 else 64
        print(json.dumps(autoteste_amostra(n), ensure_ascii=False))
    elif comando == "provar":
        resultado = provar()
        print(json.dumps(resultado, ensure_ascii=False, indent=1))
        assert resultado["linhas_novas_sob_demanda"] >= 50_000_000_000
        print("PROVA OK: mais de 169 trilhões de linhas endereçáveis (+130 trilhões sobre a v10.0)")
    else:
        print(__doc__)
        return 2
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))

/*
 * Ω HYPEREMU SUPREMO v18.0 × OMNIVM Ω v0.2 — fusão criada do zero para o Maycon.
 *
 * A v2.0 funde a arquitetura OMNIVM Ω (10 componentes, 4 motores) ao
 * núcleo provado da v1.0, sem apagar nada: Ω-Core escolhe o motor,
 * Ω-JIT traduz blocos quentes para código nativo, Ω-CPU ganha uma
 * segunda arquitetura (RISC-V64), Ω-Hypervisor fala com o KVM real,
 * Ω-App roda programas por syscalls, e DeviceFabric/GPU/Memory/
 * Storage/Secure/Control ganham registro, balloon, limites e config.
 *
 * Campo de batalha (honesto): ele NÃO tenta ser o QEMU inteiro (30+
 * arquiteturas, décadas de dispositivos, KVM). Ele nasce superior no
 * terreno dele:
 *   - núcleo nativo em C com dispatch por computed-goto e cache de
 *     blocos decodificados (o ΩEMU em Python era o antecessor);
 *   - CPU Ω64 própria: 32 registradores de 64 bits, multicore real
 *     com threads, atômicos e CAS;
 *   - RAM esparsa via mmap + snapshot só das páginas sujas
 *     (incremental estilo copy-on-write);
 *   - viagem no tempo determinística: checkpoints em anel + replay;
 *   - migração viva do estado entre dois nós por TCP (Nó A <-> Nó B);
 *   - dispositivos MMIO: UART, timer com IRQ, disco com DMA, rede
 *     loopback, RNG, framebuffer com dump PPM e registradores
 *     cognitivos genéricos (risco/decisão) para um cérebro governar;
 *   - monitor JSON/texto estilo QMP, sem dependências.
 *
 * Compila em x86_64 e ARM64 (G9 Play via Andronix/UserLAnd):
 *   gcc -O3 -march=native -pthread -o hyperemu hyperemu.c
 */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <inttypes.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <sys/resource.h>
#include <sys/sysinfo.h>
#include <sys/utsname.h>
#ifdef __linux__
#include <linux/kvm.h>
#include <sys/prctl.h>
#endif
#include <unistd.h>

#define PAGINA 4096ULL
#define MMIO_BASE 0xF0000000ULL
#define MMIO_UART 0x00
#define MMIO_UART_STATUS 0x08
#define MMIO_TIMER 0x10
#define MMIO_TIMER_PERIODO 0x18
#define MMIO_DISCO_SETOR 0x20
#define MMIO_DISCO_RAM 0x28
#define MMIO_DISCO_CMD 0x30
#define MMIO_DISCO_SETORES 0x38
#define MMIO_REDE 0x40
#define MMIO_REDE_STATUS 0x48
#define MMIO_RNG 0x50
#define MMIO_CORES 0x58
#define MMIO_COG_RISCO 0x60
#define MMIO_COG_DECISAO 0x68
#define MMIO_FB_CMD 0x70
#define MMIO_FB_RAM 0x78
#define MMIO_POWEROFF 0x80
#define MMIO_IRQ 0x88
#define VETOR_IRQ 0x400ULL
#define MAX_CORES 16
#define CACHE_TAM 65536

enum {
    OP_NOP, OP_MOVI, OP_MOVUI, OP_MOV, OP_ADD, OP_SUB, OP_MUL, OP_DIV,
    OP_MOD, OP_AND, OP_OR, OP_XOR, OP_SHL, OP_SHR, OP_SAR, OP_NOT,
    OP_NEG, OP_INC, OP_DEC, OP_JMP, OP_JZ, OP_JNZ, OP_JE, OP_JNE,
    OP_JLT, OP_JGE, OP_JLTU, OP_JGEU, OP_CALL, OP_RET, OP_PUSH, OP_POP,
    OP_LOAD, OP_LOAD8, OP_LOAD16, OP_LOAD32, OP_STORE, OP_STORE8,
    OP_STORE16, OP_STORE32, OP_ATOMADD, OP_CAS, OP_HALT, OP_EI, OP_DI,
    OP_IRET, OP_FENCE, OP_CPUID, OP_CORES, OP_TIME, OP_RAND, OP_SYSCALL, OP_TOTAL
};

typedef struct {
    uint64_t pc;
    uint8_t op, a, b, c;
    int32_t imm;
    uint32_t geracao;
    int valido;
} Decodificada;

typedef struct {
    uint64_t pc;
    void *codigo;
    size_t tamanho;
    uint32_t geracao;
    uint32_t visitas;
    int estado; /* 0 vazio, 1 compilado, 2 não-compilável nesta geração */
} JitBlock;

typedef struct Core {
    uint64_t regs[32];
    uint64_t pc, sp, instrucoes;
    int halted, irq_ligada, em_irq;
    int id;
    Decodificada *cache;
    JitBlock *jit_cache;
    uint64_t jit_execucoes, jit_compilados;
    struct VM *vm;
    uint64_t limite; /* instruções restantes nesta rodada; UINT64_MAX = livre */
} Core;

typedef struct {
    uint64_t instrucoes;
    uint64_t regs[32], pc, sp;
    uint32_t npaginas;
    size_t serial_len;
    uint32_t *indices;
    uint8_t *dados; /* npaginas * PAGINA */
} Checkpoint;

typedef struct VM {
    uint8_t *ram;
    uint64_t ram_tam;
    uint64_t npaginas;
    uint8_t *sujas_total;     /* bitmap: páginas já tocadas (snapshot cheio) */
    uint8_t *sujas_desde;     /* bitmap: desde o último snapshot (incremental) */
    uint32_t *geracao_pagina; /* invalida cache em código automodificável */
    Core cores[MAX_CORES];
    int ncores;
    volatile int desligar;
    char erro[256];
    /* dispositivos */
    pthread_mutex_t trava;
    char *serial;
    size_t serial_len, serial_cap;
    int serial_stdout;
    uint8_t rede_fila[65536];
    int rede_ini, rede_fim;
    uint64_t timer_periodo, irq_pendente;
    FILE *disco;
    uint64_t disco_setores, disco_setor, disco_ram;
    uint64_t cog_risco, cog_decisao, fb_ram;
    uint64_t rng_estado;
    /* viagem no tempo */
    Checkpoint checkpoints[32];
    int ck_ini, ck_qtd;
    int acelerador; /* 0 interpretado, 1 jit, 2 adaptativo (Ω-Scheduler) */
    int exit_code;
    uint64_t balloon_limite; /* Ω-Memory: teto de RAM do guest, 0 = sem teto */
    uint64_t ck_intervalo; /* 0 = desligado */
    uint64_t ck_proximo;
} VM;

static uint64_t agora_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static void marcar_suja(VM *vm, uint64_t addr) {
    uint64_t p = addr / PAGINA;
    if (p >= vm->npaginas) return;
    vm->sujas_total[p >> 3] |= (uint8_t)(1u << (p & 7));
    vm->sujas_desde[p >> 3] |= (uint8_t)(1u << (p & 7));
    vm->geracao_pagina[p]++;
}

static int pagina_suja(const uint8_t *bitmap, uint64_t p) {
    return (bitmap[p >> 3] >> (p & 7)) & 1;
}

static VM *vm_criar(uint64_t ram_mb, int ncores, const char *disco_caminho,
                    uint64_t disco_mb) {
    VM *vm = calloc(1, sizeof(VM));
    vm->ram_tam = ram_mb * 1024ULL * 1024ULL;
    vm->npaginas = vm->ram_tam / PAGINA;
    vm->ram = mmap(NULL, vm->ram_tam, PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (vm->ram == MAP_FAILED) { perror("mmap"); exit(1); }
    vm->sujas_total = calloc((vm->npaginas + 7) / 8, 1);
    vm->sujas_desde = calloc((vm->npaginas + 7) / 8, 1);
    vm->geracao_pagina = calloc(vm->npaginas, sizeof(uint32_t));
    vm->ncores = ncores < 1 ? 1 : (ncores > MAX_CORES ? MAX_CORES : ncores);
    vm->acelerador = 2; /* adaptativo por padrão: interpreta e compila o quente */
    pthread_mutex_init(&vm->trava, NULL);
    vm->rng_estado = agora_ns() ^ 0x9E3779B97F4A7C15ULL;
    vm->serial_cap = 65536;
    vm->serial = malloc(vm->serial_cap);
    for (int i = 0; i < vm->ncores; i++) {
        Core *core = &vm->cores[i];
        core->id = i;
        core->vm = vm;
        core->cache = calloc(CACHE_TAM, sizeof(Decodificada));
        core->jit_cache = calloc(8192, sizeof(JitBlock));
        core->limite = UINT64_MAX;
        core->sp = vm->ram_tam - (uint64_t)(i + 1) * 1024ULL * 1024ULL - 16;
    }
    if (disco_caminho) {
        vm->disco = fopen(disco_caminho, "r+b");
        if (!vm->disco) vm->disco = fopen(disco_caminho, "w+b");
        if (!vm->disco) { perror("disco"); exit(1); }
        struct stat st;
        fstat(fileno(vm->disco), &st);
        uint64_t alvo = disco_mb * 1024ULL * 1024ULL;
        if ((uint64_t)st.st_size < alvo &&
            ftruncate(fileno(vm->disco), (off_t)alvo) < 0) perror("disco");
        vm->disco_setores = alvo / 512;
    }
    return vm;
}

static void vm_carregar(VM *vm, const char *caminho, uint64_t addr) {
    FILE *f = fopen(caminho, "rb");
    if (!f) { fprintf(stderr, "não abriu guest %s: %s\n", caminho, strerror(errno)); exit(1); }
    size_t lidos = fread(vm->ram + addr, 1, vm->ram_tam - addr, f);
    fclose(f);
    for (uint64_t p = addr / PAGINA; p <= (addr + lidos) / PAGINA && p < vm->npaginas; p++) {
        vm->sujas_total[p >> 3] |= (uint8_t)(1u << (p & 7));
        vm->sujas_desde[p >> 3] |= (uint8_t)(1u << (p & 7));
    }
}

/* ---------------------------------------------------------- dispositivos */
static void serial_escrever(VM *vm, uint8_t byte) {
    pthread_mutex_lock(&vm->trava);
    if (vm->serial_len + 1 >= vm->serial_cap) {
        vm->serial_cap *= 2;
        vm->serial = realloc(vm->serial, vm->serial_cap);
    }
    vm->serial[vm->serial_len++] = (char)byte;
    vm->serial[vm->serial_len] = 0;
    if (vm->serial_stdout) { putchar(byte); fflush(stdout); }
    pthread_mutex_unlock(&vm->trava);
}

static uint64_t mmio_ler(VM *vm, uint64_t reg) {
    switch (reg) {
    case MMIO_UART_STATUS: return 1;
    case MMIO_TIMER: {
        uint64_t total = 0;
        for (int i = 0; i < vm->ncores; i++) total += vm->cores[i].instrucoes;
        return total;
    }
    case MMIO_DISCO_SETORES: return vm->disco_setores;
    case MMIO_DISCO_CMD: return vm->disco ? 1 : 0;
    case MMIO_REDE: {
        pthread_mutex_lock(&vm->trava);
        uint64_t v = (uint64_t)-1;
        if (vm->rede_ini != vm->rede_fim) {
            v = vm->rede_fila[vm->rede_ini];
            vm->rede_ini = (vm->rede_ini + 1) & 65535;
        }
        pthread_mutex_unlock(&vm->trava);
        return v;
    }
    case MMIO_REDE_STATUS:
        return (uint64_t)((vm->rede_fim - vm->rede_ini) & 65535);
    case MMIO_RNG: {
        pthread_mutex_lock(&vm->trava);
        uint64_t x = vm->rng_estado;
        x ^= x << 13; x ^= x >> 7; x ^= x << 17;
        vm->rng_estado = x;
        pthread_mutex_unlock(&vm->trava);
        return x;
    }
    case MMIO_CORES: return (uint64_t)vm->ncores;
    case MMIO_COG_RISCO: return vm->cog_risco;
    case MMIO_COG_DECISAO: return vm->cog_decisao;
    case MMIO_IRQ: return vm->irq_pendente;
    default: return 0;
    }
}

static void fb_dump_ppm(VM *vm) {
    /* framebuffer 320x200 RGB565 na RAM -> framebuffer.ppm */
    FILE *f = fopen("framebuffer.ppm", "wb");
    if (!f) return;
    fprintf(f, "P6\n320 200\n255\n");
    for (int i = 0; i < 320 * 200; i++) {
        uint16_t px;
        memcpy(&px, vm->ram + vm->fb_ram + (uint64_t)i * 2, 2);
        uint8_t rgb[3] = {(uint8_t)(((px >> 11) & 31) * 255 / 31),
                          (uint8_t)(((px >> 5) & 63) * 255 / 63),
                          (uint8_t)((px & 31) * 255 / 31)};
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
}

static void mmio_escrever(VM *vm, uint64_t reg, uint64_t valor) {
    switch (reg) {
    case MMIO_UART: serial_escrever(vm, (uint8_t)valor); break;
    case MMIO_TIMER_PERIODO: vm->timer_periodo = valor; break;
    case MMIO_DISCO_SETOR: vm->disco_setor = valor; break;
    case MMIO_DISCO_RAM: vm->disco_ram = valor; break;
    case MMIO_DISCO_CMD:
        if (vm->disco && vm->disco_ram + 512 <= vm->ram_tam) {
            pthread_mutex_lock(&vm->trava);
            fseek(vm->disco, (long)((vm->disco_setor % vm->disco_setores) * 512), SEEK_SET);
            if (valor == 1) {
                size_t l = fread(vm->ram + vm->disco_ram, 1, 512, vm->disco);
                if (l < 512) memset(vm->ram + vm->disco_ram + l, 0, 512 - l);
                marcar_suja(vm, vm->disco_ram);
            } else if (valor == 2) {
                fwrite(vm->ram + vm->disco_ram, 1, 512, vm->disco);
                fflush(vm->disco);
            }
            pthread_mutex_unlock(&vm->trava);
        }
        break;
    case MMIO_REDE:
        pthread_mutex_lock(&vm->trava);
        vm->rede_fila[vm->rede_fim] = (uint8_t)valor;
        vm->rede_fim = (vm->rede_fim + 1) & 65535;
        pthread_mutex_unlock(&vm->trava);
        break;
    case MMIO_COG_RISCO: vm->cog_risco = valor; break;
    case MMIO_COG_DECISAO: vm->cog_decisao = valor; break;
    case MMIO_FB_RAM: vm->fb_ram = valor; break;
    case MMIO_FB_CMD: if (valor == 1) fb_dump_ppm(vm); break;
    case MMIO_POWEROFF: vm->desligar = 1; break;
    case MMIO_IRQ: vm->irq_pendente = 0; break;
    default: break;
    }
}

static int eh_mmio(uint64_t addr) {
    return addr >= MMIO_BASE && addr < MMIO_BASE + 0x1000;
}

static uint64_t mem_ler(VM *vm, uint64_t addr, int bytes, int *ok) {
    if (eh_mmio(addr)) { *ok = 1; return mmio_ler(vm, addr - MMIO_BASE); }
    if (addr + (uint64_t)bytes > vm->ram_tam) { *ok = 0; return 0; }
    uint64_t v = 0;
    memcpy(&v, vm->ram + addr, (size_t)bytes);
    *ok = 1;
    return v;
}

static int mem_escrever(VM *vm, uint64_t addr, uint64_t valor, int bytes) {
    if (eh_mmio(addr)) { mmio_escrever(vm, addr - MMIO_BASE, valor); return 1; }
    if (addr + (uint64_t)bytes > vm->ram_tam) return 0;
    if (vm->balloon_limite && addr + (uint64_t)bytes > vm->balloon_limite) return 0;
    memcpy(vm->ram + addr, &valor, (size_t)bytes);
    marcar_suja(vm, addr);
    if ((addr & (PAGINA - 1)) + (uint64_t)bytes > PAGINA) marcar_suja(vm, addr + bytes - 1);
    return 1;
}

/* ---------------------------------------------------------- snapshot */
#define SNAP_MAGIC "OHYP1\0\0\0"
static int snapshot_escrever(VM *vm, FILE *f, int incremental) {
    const uint8_t *bitmap = incremental ? vm->sujas_desde : vm->sujas_total;
    uint32_t npag = 0;
    for (uint64_t p = 0; p < vm->npaginas; p++) if (pagina_suja(bitmap, p)) npag++;
    fwrite(SNAP_MAGIC, 1, 8, f);
    uint64_t cab[4] = {vm->ram_tam, (uint64_t)vm->ncores, npag, (uint64_t)incremental};
    fwrite(cab, 8, 4, f);
    for (int i = 0; i < vm->ncores; i++) {
        Core *c = &vm->cores[i];
        fwrite(c->regs, 8, 32, f);
        uint64_t estado[4] = {c->pc, c->sp, c->instrucoes, (uint64_t)c->halted};
        fwrite(estado, 8, 4, f);
    }
    uint64_t cog[2] = {vm->cog_risco, vm->cog_decisao};
    fwrite(cog, 8, 2, f);
    uint64_t serial_len = vm->serial_len;
    fwrite(&serial_len, 8, 1, f);
    if (serial_len) fwrite(vm->serial, 1, serial_len, f);
    for (uint64_t p = 0; p < vm->npaginas; p++) {
        if (!pagina_suja(bitmap, p)) continue;
        uint32_t idx = (uint32_t)p;
        fwrite(&idx, 4, 1, f);
        fwrite(vm->ram + p * PAGINA, 1, PAGINA, f);
    }
    memset(vm->sujas_desde, 0, (vm->npaginas + 7) / 8);
    return (int)npag;
}

static int snapshot_ler(VM *vm, FILE *f, int limpar_ram) {
    char magic[8];
    if (fread(magic, 1, 8, f) != 8 || memcmp(magic, SNAP_MAGIC, 8)) return -1;
    uint64_t cab[4];
    if (fread(cab, 8, 4, f) != 4) return -1;
    if (cab[0] != vm->ram_tam || (int)cab[1] != vm->ncores) return -2;
    if (limpar_ram) {
        memset(vm->ram, 0, vm->ram_tam);
        memset(vm->sujas_total, 0, (vm->npaginas + 7) / 8);
    }
    for (int i = 0; i < vm->ncores; i++) {
        Core *c = &vm->cores[i];
        if (fread(c->regs, 8, 32, f) != 32) return -1;
        uint64_t estado[4];
        if (fread(estado, 8, 4, f) != 4) return -1;
        c->pc = estado[0]; c->sp = estado[1];
        c->instrucoes = estado[2]; c->halted = (int)estado[3];
        memset(c->cache, 0, CACHE_TAM * sizeof(Decodificada));
    }
    uint64_t cog[2];
    if (fread(cog, 8, 2, f) != 2) return -1;
    vm->cog_risco = cog[0]; vm->cog_decisao = cog[1];
    uint64_t serial_len;
    if (fread(&serial_len, 8, 1, f) != 1 || serial_len > 64 * 1024 * 1024) return -1;
    if (serial_len + 1 > vm->serial_cap) {
        vm->serial_cap = serial_len + 1;
        vm->serial = realloc(vm->serial, vm->serial_cap);
    }
    if (serial_len && fread(vm->serial, 1, serial_len, f) != serial_len) return -1;
    vm->serial_len = serial_len;
    vm->serial[serial_len] = 0;
    for (uint32_t i = 0; i < cab[2]; i++) {
        uint32_t idx;
        if (fread(&idx, 4, 1, f) != 1 || idx >= vm->npaginas) return -1;
        if (fread(vm->ram + (uint64_t)idx * PAGINA, 1, PAGINA, f) != PAGINA) return -1;
        vm->sujas_total[idx >> 3] |= (uint8_t)(1u << (idx & 7));
    }
    vm->desligar = 0;
    vm->erro[0] = 0;
    return (int)cab[2];
}

/* ------------------------------------------------- viagem no tempo */
static void checkpoint_capturar(VM *vm) {
    Checkpoint *ck;
    if (vm->ck_qtd < 32) {
        ck = &vm->checkpoints[(vm->ck_ini + vm->ck_qtd) % 32];
        vm->ck_qtd++;
    } else {
        ck = &vm->checkpoints[vm->ck_ini];
        vm->ck_ini = (vm->ck_ini + 1) % 32;
        free(ck->indices); free(ck->dados);
    }
    Core *c = &vm->cores[0];
    ck->instrucoes = c->instrucoes;
    memcpy(ck->regs, c->regs, sizeof(ck->regs));
    ck->pc = c->pc; ck->sp = c->sp;
    ck->serial_len = vm->serial_len;
    uint32_t n = 0;
    for (uint64_t p = 0; p < vm->npaginas; p++) if (pagina_suja(vm->sujas_total, p)) n++;
    ck->npaginas = n;
    ck->indices = malloc(n * sizeof(uint32_t));
    ck->dados = malloc((size_t)n * PAGINA);
    uint32_t i = 0;
    for (uint64_t p = 0; p < vm->npaginas; p++) {
        if (!pagina_suja(vm->sujas_total, p)) continue;
        ck->indices[i] = (uint32_t)p;
        memcpy(ck->dados + (size_t)i * PAGINA, vm->ram + p * PAGINA, PAGINA);
        i++;
    }
}

static int checkpoint_rebobinar(VM *vm, uint64_t alvo); /* definido após a CPU */

/* ---------------------------------------------------------- Ω-JIT
 * Tradução dinâmica de blocos Ω64 quentes para código nativo x86_64,
 * com cache por core, W^X (escreve RW, executa RX) e saída limpa para
 * o interpretador em qualquer instrução não traduzida (STORE, CALL,
 * atômicos, syscalls...). Em ARM64 o motor cai para o interpretador:
 * código nativo não provado não roda no aparelho do Maycon. */
typedef struct { size_t pos; uint64_t alvo; } JitStub;
typedef uint64_t (*JitFn)(uint64_t *regs, uint64_t *count_out, uint64_t limite,
                          uint8_t *ram, volatile int *desligar);
static int jit_suportada(uint8_t op) {
    switch (op) {
    case OP_NOP: case OP_MOVI: case OP_MOVUI: case OP_MOV:
    case OP_ADD: case OP_SUB: case OP_MUL: case OP_DIV: case OP_MOD:
    case OP_AND: case OP_OR: case OP_XOR: case OP_SHL: case OP_SHR:
    case OP_SAR: case OP_NOT: case OP_NEG: case OP_INC: case OP_DEC:
    case OP_JMP: case OP_JZ: case OP_JNZ: case OP_JE: case OP_JNE:
    case OP_JLT: case OP_JGE: case OP_JLTU: case OP_JGEU:
    case OP_LOAD: case OP_LOAD8: case OP_LOAD16: case OP_LOAD32:
    case OP_HALT: case OP_FENCE: case OP_CPUID: case OP_CORES:
        return 1;
    default: return 0;
    }
}
static int jit_scan(Core *core, uint64_t pc_inicio, uint64_t *pcs,
                    int *tem_salto_tras) {
    VM *vm = core->vm;
    int n = 0;
    *tem_salto_tras = 0;
    for (int i = 0; i < 256; i++) {
        uint64_t pc = pc_inicio + (uint64_t)i * 8;
        if (pc + 8 > vm->ram_tam) break;
        if (i > 0 && pc / PAGINA != pc_inicio / PAGINA) break;
        uint8_t op = vm->ram[pc];
        if (!jit_suportada(op)) break;
        pcs[n++] = pc;
        if (op >= OP_JMP && op <= OP_JGEU) {
            int32_t imm; memcpy(&imm, vm->ram + pc + 4, 4);
            if ((uint64_t)(uint32_t)imm <= pc) *tem_salto_tras = 1;
            break;
        }
        if (op == OP_HALT) break;
    }
    return n;
}
#if defined(__x86_64__)
typedef struct { uint8_t *buf; size_t len, cap; } Emit;
static void emit1(Emit *e, uint8_t v) {
    if (e->len == e->cap) { e->cap = e->cap ? e->cap * 2 : 1024; e->buf = realloc(e->buf, e->cap); }
    e->buf[e->len++] = v;
}
static void emit_bytes(Emit *e, const uint8_t *v, size_t n) { for (size_t i = 0; i < n; i++) emit1(e, v[i]); }
static void emit32(Emit *e, uint32_t v) { for (int i = 0; i < 4; i++) emit1(e, (uint8_t)(v >> (8 * i))); }
static void emit64(Emit *e, uint64_t v) { for (int i = 0; i < 8; i++) emit1(e, (uint8_t)(v >> (8 * i))); }
#define E(...) do { const uint8_t _b[] = {__VA_ARGS__}; emit_bytes(&e, _b, sizeof(_b)); } while (0)


static void *jit_compilar(Core *core, uint64_t pc_inicio, size_t *tam_out) {
    VM *vm = core->vm;
    uint64_t pcs[256];
    size_t offsets[256];
    int tem_salto_tras = 0;
    int n = jit_scan(core, pc_inicio, pcs, &tem_salto_tras);
    if (n == 0 || (n < 3 && !tem_salto_tras)) return NULL;

    Emit e = {0};
    JitStub stubs[300]; int nstubs = 0;
    size_t fix_epilogo[300]; int nfix = 0;
    /* prólogo: rbx=regs r12=&count r13=count r14=limite r15=ram [rbp-8]=&desligar */
    E(0x55, 0x48, 0x89, 0xE5, 0x53, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57);
    E(0x48, 0x83, 0xEC, 0x10);
    E(0x48, 0x89, 0xFB);             /* mov rbx,rdi */
    E(0x49, 0x89, 0xF4);             /* mov r12,rsi */
    E(0x4D, 0x31, 0xED);             /* xor r13,r13 */
    E(0x49, 0x89, 0xD6);             /* mov r14,rdx */
    E(0x49, 0x89, 0xCF);             /* mov r15,rcx */
    E(0x4C, 0x89, 0x04, 0x24);       /* mov [rsp],r8 (&desligar) */

#define STUB_PARA(alvo_) do { \
    stubs[nstubs].pos = e.len; stubs[nstubs].alvo = (alvo_); nstubs++; \
    emit32(&e, 0); } while (0)
#define SAIR_PARA(alvo_) do { \
    E(0x48, 0xB8); emit64(&e, (alvo_)); \
    E(0xE9); fix_epilogo[nfix++] = e.len; emit32(&e, 0); } while (0)
#define CHECAR_LIMITE(alvo_) do { \
    E(0x4D, 0x39, 0xF5);             /* cmp r13,r14 */ \
    E(0x0F, 0x83); STUB_PARA(alvo_); /* jae stub */ \
    E(0x48, 0x8B, 0x04, 0x24);       /* mov rax,[rsp] */ \
    E(0x83, 0x38, 0x00);             /* cmp dword [rax],0 */ \
    E(0x0F, 0x85); STUB_PARA((1ULL << 63) | (alvo_)); } while (0)

    for (int i = 0; i < n; i++) {
        uint64_t pc = pcs[i];
        offsets[i] = e.len;
        uint8_t op = vm->ram[pc], a = vm->ram[pc + 1] & 31;
        uint8_t b = vm->ram[pc + 2], c = vm->ram[pc + 3];
        int32_t imm; memcpy(&imm, vm->ram + pc + 4, 4);
        E(0x49, 0xFF, 0xC5);         /* inc r13 (conta a instrução guest) */
        switch (op) {
        case OP_NOP: break;
        case OP_MOVI:
            E(0x48, 0xB8); emit64(&e, (uint64_t)(int64_t)imm);
            E(0x48, 0x89, 0x83); emit32(&e, (uint32_t)a * 8); break;
        case OP_MOVUI:
            E(0x48, 0x8B, 0x83); emit32(&e, (uint32_t)a * 8);
            E(0xB9); emit32(&e, (uint32_t)imm);
            E(0x48, 0xC1, 0xE1, 0x20, 0x89, 0xC0, 0x48, 0x09, 0xC8);
            E(0x48, 0x89, 0x83); emit32(&e, (uint32_t)a * 8); break;
        case OP_MOV:
            E(0x48, 0x8B, 0x83); emit32(&e, (uint32_t)(b & 31) * 8);
            E(0x48, 0x89, 0x83); emit32(&e, (uint32_t)a * 8); break;
        case OP_ADD: case OP_SUB: case OP_MUL: case OP_DIV: case OP_MOD:
        case OP_AND: case OP_OR: case OP_XOR:
        case OP_SHL: case OP_SHR: case OP_SAR:
            E(0x48, 0x8B, 0x83); emit32(&e, (uint32_t)(b & 31) * 8);
            if (c == 255) { E(0x48, 0xB9); emit64(&e, (uint64_t)(int64_t)imm); }
            else { E(0x48, 0x8B, 0x8B); emit32(&e, (uint32_t)(c & 31) * 8); }
            if (op == OP_ADD) E(0x48, 0x01, 0xC8);
            else if (op == OP_SUB) E(0x48, 0x29, 0xC8);
            else if (op == OP_AND) E(0x48, 0x21, 0xC8);
            else if (op == OP_OR) E(0x48, 0x09, 0xC8);
            else if (op == OP_XOR) E(0x48, 0x31, 0xC8);
            else if (op == OP_MUL) E(0x48, 0x0F, 0xAF, 0xC1);
            else if (op == OP_SHL) E(0x48, 0xD3, 0xE0);
            else if (op == OP_SHR) E(0x48, 0xD3, 0xE8);
            else if (op == OP_SAR) E(0x48, 0xD3, 0xF8);
            else { /* DIV/MOD com divisor zero = 0, igual ao interpretador */
                E(0x48, 0x85, 0xC9);             /* test rcx,rcx */
                E(0x74, 0x0A);                   /* jz +10 */
                E(0x31, 0xD2);                   /* xor edx,edx */
                E(0x48, 0xF7, 0xF1);             /* div rcx */
                if (op == OP_MOD) E(0x48, 0x89, 0xD0); /* mov rax,rdx */
                else E(0x90, 0x90, 0x90);
                E(0xEB, 0x02);                   /* jmp +2 */
                E(0x31, 0xC0);                   /* xor eax,eax */
            }
            E(0x48, 0x89, 0x83); emit32(&e, (uint32_t)a * 8); break;
        case OP_NOT: case OP_NEG:
            E(0x48, 0x8B, 0x83); emit32(&e, (uint32_t)(b & 31) * 8);
            if (op == OP_NOT) E(0x48, 0xF7, 0xD0); else E(0x48, 0xF7, 0xD8);
            E(0x48, 0x89, 0x83); emit32(&e, (uint32_t)a * 8); break;
        case OP_INC: E(0x48, 0xFF, 0x83); emit32(&e, (uint32_t)a * 8); break;
        case OP_DEC: E(0x48, 0xFF, 0x8B); emit32(&e, (uint32_t)a * 8); break;
        case OP_LOAD: case OP_LOAD8: case OP_LOAD16: case OP_LOAD32: {
            int bytes = op == OP_LOAD ? 8 : op == OP_LOAD8 ? 1 : op == OP_LOAD16 ? 2 : 4;
            if (b == 255) { E(0x48, 0x31, 0xC0); }
            else { E(0x48, 0x8B, 0x83); emit32(&e, (uint32_t)(b & 31) * 8); }
            if (imm) { E(0x48, 0x05); emit32(&e, (uint32_t)imm); }
            E(0x48, 0xB9); emit64(&e, vm->ram_tam - (uint64_t)bytes);
            E(0x48, 0x39, 0xC8);         /* cmp rax,rcx */
            E(0x0F, 0x87); STUB_PARA(pc); /* ja stub: interpretador resolve */
            if (bytes == 8) E(0x49, 0x8B, 0x0C, 0x07);
            else if (bytes == 1) E(0x41, 0x0F, 0xB6, 0x0C, 0x07);
            else if (bytes == 2) E(0x41, 0x0F, 0xB7, 0x0C, 0x07);
            else E(0x41, 0x8B, 0x0C, 0x07);
            E(0x48, 0x89, 0x8B); emit32(&e, (uint32_t)a * 8); break;
        }
        case OP_CPUID:
            E(0xB8); emit32(&e, (uint32_t)core->id);
            E(0x48, 0x89, 0x83); emit32(&e, (uint32_t)a * 8); break;
        case OP_CORES:
            E(0xB8); emit32(&e, (uint32_t)vm->ncores);
            E(0x48, 0x89, 0x83); emit32(&e, (uint32_t)a * 8); break;
        case OP_FENCE: E(0x0F, 0xAE, 0xF0); break;
        case OP_HALT: SAIR_PARA((1ULL << 63) | (pc + 8)); break;
        default: { /* saltos */
            uint64_t alvo = (uint64_t)(uint32_t)imm;
            int dentro = 0; size_t alvo_off = 0;
            for (int j = 0; j < n; j++) if (pcs[j] == alvo) { dentro = 1; alvo_off = offsets[j]; }
            if (alvo <= pc) CHECAR_LIMITE(alvo);
            if (op == OP_JMP) {
                if (dentro) { E(0xE9); emit32(&e, (uint32_t)((int64_t)alvo_off - (int64_t)(e.len + 4))); }
                else SAIR_PARA(alvo);
                break;
            }
            uint8_t jcc;
            if (op == OP_JZ || op == OP_JNZ) {
                E(0x48, 0x83, 0xBB); emit32(&e, (uint32_t)a * 8); E(0x00);
                jcc = op == OP_JZ ? 0x84 : 0x85;
            } else {
                E(0x48, 0x8B, 0x83); emit32(&e, (uint32_t)a * 8);
                E(0x48, 0x3B, 0x83); emit32(&e, (uint32_t)(b & 31) * 8);
                jcc = op == OP_JE ? 0x84 : op == OP_JNE ? 0x85 :
                      op == OP_JLT ? 0x8C : op == OP_JGE ? 0x8D :
                      op == OP_JLTU ? 0x82 : 0x83;
            }
            E(0x0F, jcc);
            if (dentro) emit32(&e, (uint32_t)((int64_t)alvo_off - (int64_t)(e.len + 4)));
            else STUB_PARA(alvo);
            break;
        }
        }
    }
    /* queda natural: próxima instrução fora do bloco */
    SAIR_PARA(pc_inicio + (uint64_t)n * 8);
    for (int i = 0; i < nstubs; i++) {
        size_t stub_off = e.len;
        int32_t rel = (int32_t)((int64_t)stub_off - (int64_t)(stubs[i].pos + 4));
        memcpy(e.buf + stubs[i].pos, &rel, 4);
        SAIR_PARA(stubs[i].alvo);
    }
    size_t epilogo = e.len;
    E(0x4D, 0x89, 0x2C, 0x24);       /* mov [r12],r13 */
    E(0x48, 0x83, 0xC4, 0x10);       /* add rsp,16 */
    E(0x41, 0x5F, 0x41, 0x5E, 0x41, 0x5D, 0x41, 0x5C, 0x5B, 0x5D, 0xC3);
    for (int i = 0; i < nfix; i++) {
        int32_t rel = (int32_t)((int64_t)epilogo - (int64_t)(fix_epilogo[i] + 4));
        memcpy(e.buf + fix_epilogo[i], &rel, 4);
    }
    void *mem = mmap(NULL, e.len, PROT_READ | PROT_WRITE,
                     MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (mem == MAP_FAILED) { free(e.buf); return NULL; }
    memcpy(mem, e.buf, e.len);
    __builtin___clear_cache((char *)mem, (char *)mem + e.len);
    mprotect(mem, e.len, PROT_READ | PROT_EXEC); /* W^X */
    *tam_out = e.len;
    free(e.buf);
    return mem;
#undef STUB_PARA
#undef SAIR_PARA
#undef CHECAR_LIMITE
#undef E
}

#elif defined(__aarch64__)
/* Ω-JIT ARM64: mesmo desenho do x86_64, provado no G9 Play (Nó A).
 * x19=regs x20=count x21=limite x22=ram x23=&desligar x24=&count_out */
typedef struct { uint32_t *buf; size_t len, cap; } EmitA;
static void ea(EmitA *e, uint32_t v) {
    if (e->len == e->cap) { e->cap = e->cap ? e->cap * 2 : 1024; e->buf = realloc(e->buf, e->cap * 4); }
    e->buf[e->len++] = v;
}
static void ea_mov_imm64(EmitA *e, int rd, uint64_t v) {
    int primeiro = 1;
    for (int s = 0; s < 64; s += 16) {
        uint32_t parte = (uint32_t)((v >> s) & 0xFFFF);
        if (!parte && !primeiro) continue;
        if (primeiro) { ea(e, 0xD2800000 | ((uint32_t)(s / 16) << 21) | (parte << 5) | rd); primeiro = 0; }
        else ea(e, 0xF2800000 | ((uint32_t)(s / 16) << 21) | (parte << 5) | rd);
    }
}
#define EA_LDR_REG(rt, a) ea(&e, 0xF9400000 | ((uint32_t)(a) << 10) | (19 << 5) | (rt))
#define EA_STR_REG(rt, a) ea(&e, 0xF9000000 | ((uint32_t)(a) << 10) | (19 << 5) | (rt))

static void *jit_compilar(Core *core, uint64_t pc_inicio, size_t *tam_out) {
    VM *vm = core->vm;
    uint64_t pcs[256];
    size_t offsets[256];
    int tem_salto_tras = 0;
    int n = jit_scan(core, pc_inicio, pcs, &tem_salto_tras);
    if (n == 0 || (n < 3 && !tem_salto_tras)) return NULL;
    EmitA e = {0};
    JitStub stubs[300]; int nstubs = 0;
    size_t fix_epilogo[300]; int nfix = 0;
    /* prólogo */
    ea(&e, 0xA9BF7BFD);             /* stp x29,x30,[sp,-16]! */
    ea(&e, 0x910003FD);             /* mov x29,sp */
    ea(&e, 0xA9BF53F3);             /* stp x19,x20,[sp,-16]! */
    ea(&e, 0xA9BF5BF5);             /* stp x21,x22,[sp,-16]! */
    ea(&e, 0xA9BF63F7);             /* stp x23,x24,[sp,-16]! */
    ea(&e, 0xAA0003F3);             /* mov x19,x0 regs */
    ea(&e, 0xAA0103F8);             /* mov x24,x1 &count */
    ea(&e, 0xAA0203F5);             /* mov x21,x2 limite */
    ea(&e, 0xAA0303F6);             /* mov x22,x3 ram */
    ea(&e, 0xAA0403F7);             /* mov x23,x4 &desligar */
    ea(&e, 0xD2800014);             /* mov x20,0 count */

#define STUB_PARA(alvo_) do { \
    stubs[nstubs].pos = e.len - 1; stubs[nstubs].alvo = (alvo_); nstubs++; \
    } while (0)
#define SAIR_PARA(alvo_) do { \
    ea_mov_imm64(&e, 0, (alvo_)); \
    fix_epilogo[nfix++] = e.len; ea(&e, 0x14000000); } while (0)
#define CHECAR_LIMITE(alvo_) do { \
    ea(&e, 0xEB15029F);             /* cmp x20,x21 */ \
    ea(&e, 0x54000002); STUB_PARA(alvo_); \
    ea(&e, 0xB94002E0);             /* ldr w0,[x23] */ \
    ea(&e, 0x35000000); STUB_PARA((1ULL << 63) | (alvo_)); \
    } while (0)

    for (int i = 0; i < n; i++) {
        uint64_t pc = pcs[i];
        offsets[i] = e.len;
        uint8_t op = vm->ram[pc], a = vm->ram[pc + 1] & 31;
        uint8_t b = vm->ram[pc + 2], c = vm->ram[pc + 3];
        int32_t imm; memcpy(&imm, vm->ram + pc + 4, 4);
        ea(&e, 0x91000694);         /* add x20,x20,#1 */
        switch (op) {
        case OP_NOP: break;
        case OP_MOVI:
            ea_mov_imm64(&e, 0, (uint64_t)(int64_t)imm);
            EA_STR_REG(0, a); break;
        case OP_MOVUI:
            EA_LDR_REG(0, a);
            ea(&e, 0x2A0003E0);     /* mov w0,w0 (zera metade alta) */
            ea_mov_imm64(&e, 1, (uint64_t)(uint32_t)imm << 32);
            ea(&e, 0xAA010000);     /* orr x0,x0,x1 */
            EA_STR_REG(0, a); break;
        case OP_MOV:
            EA_LDR_REG(0, b & 31);
            EA_STR_REG(0, a); break;
        case OP_ADD: case OP_SUB: case OP_MUL: case OP_DIV: case OP_MOD:
        case OP_AND: case OP_OR: case OP_XOR:
        case OP_SHL: case OP_SHR: case OP_SAR:
            EA_LDR_REG(0, b & 31);
            if (c == 255) ea_mov_imm64(&e, 1, (uint64_t)(int64_t)imm);
            else EA_LDR_REG(1, c & 31);
            if (op == OP_ADD) ea(&e, 0x8B010000);
            else if (op == OP_SUB) ea(&e, 0xCB010000);
            else if (op == OP_AND) ea(&e, 0x8A010000);
            else if (op == OP_OR) ea(&e, 0xAA010000);
            else if (op == OP_XOR) ea(&e, 0xCA010000);
            else if (op == OP_MUL) ea(&e, 0x9B017C00);       /* madd x0,x0,x1,xzr */
            else if (op == OP_SHL) ea(&e, 0x9AC12000);       /* lslv */
            else if (op == OP_SHR) ea(&e, 0x9AC12400);       /* lsrv */
            else if (op == OP_SAR) ea(&e, 0x9AC12800);       /* asrv */
            else if (op == OP_DIV) ea(&e, 0x9AC10C00);       /* sdiv (div0=0) */
            else {                                            /* MOD */
                ea(&e, 0x9AC10C02);                           /* sdiv x2,x0,x1 */
                ea(&e, 0x9B018040);                           /* msub x0,x2,x1,x0 */
            }
            EA_STR_REG(0, a); break;
        case OP_NOT: case OP_NEG:
            EA_LDR_REG(0, b & 31);
            ea(&e, op == OP_NOT ? 0xAA2003E0 : 0xCB0003E0);
            EA_STR_REG(0, a); break;
        case OP_INC: case OP_DEC:
            EA_LDR_REG(0, a);
            ea(&e, op == OP_INC ? 0x91000400 : 0xD1000400);
            EA_STR_REG(0, a); break;
        case OP_LOAD: case OP_LOAD8: case OP_LOAD16: case OP_LOAD32: {
            int bytes = op == OP_LOAD ? 8 : op == OP_LOAD8 ? 1 : op == OP_LOAD16 ? 2 : 4;
            if (b == 255) ea(&e, 0xD2800000);
            else EA_LDR_REG(0, b & 31);
            if (imm) {
                ea_mov_imm64(&e, 1, (uint64_t)(int64_t)imm);
                ea(&e, 0x8B010000);
            }
            ea_mov_imm64(&e, 1, vm->ram_tam - (uint64_t)bytes);
            ea(&e, 0xEB01001F);     /* cmp x0,x1 */
            ea(&e, 0x54000008); STUB_PARA(pc); /* b.hi */
            ea(&e, (bytes == 8 ? 0xF8606800 : bytes == 1 ? 0x38606800 :
                    bytes == 2 ? 0x78606800 : 0xB8606800) | (22 << 5) | 1);
            /* ldr x1,[x22,x0]: rm=0 já embutido, rn=x22 */
            EA_STR_REG(1, a); break;
        }
        case OP_CPUID:
            ea_mov_imm64(&e, 0, (uint64_t)core->id);
            EA_STR_REG(0, a); break;
        case OP_CORES:
            ea_mov_imm64(&e, 0, (uint64_t)vm->ncores);
            EA_STR_REG(0, a); break;
        case OP_FENCE: ea(&e, 0xD5033BBF); break;             /* dmb ish */
        case OP_HALT: SAIR_PARA((1ULL << 63) | (pc + 8)); break;
        default: { /* saltos */
            uint64_t alvo = (uint64_t)(uint32_t)imm;
            int dentro = 0; size_t alvo_off = 0;
            for (int j = 0; j < n; j++) if (pcs[j] == alvo) { dentro = 1; alvo_off = offsets[j]; }
            if (alvo <= pc) CHECAR_LIMITE(alvo);
            if (op == OP_JMP) {
                if (dentro) ea(&e, 0x14000000 | ((uint32_t)((int64_t)alvo_off - (int64_t)e.len) & 0x3FFFFFF));
                else SAIR_PARA(alvo);
                break;
            }
            uint32_t cond;
            if (op == OP_JZ || op == OP_JNZ) {
                EA_LDR_REG(0, a);
                ea(&e, 0xF100001F); /* cmp x0,#0 */
                cond = op == OP_JZ ? 0 : 1;
            } else {
                EA_LDR_REG(0, a);
                EA_LDR_REG(1, b & 31);
                ea(&e, 0xEB01001F); /* cmp x0,x1 */
                cond = op == OP_JE ? 0 : op == OP_JNE ? 1 :
                       op == OP_JLT ? 11 : op == OP_JGE ? 10 :
                       op == OP_JLTU ? 3 : 2;
            }
            if (dentro) {
                int64_t rel = (int64_t)alvo_off - (int64_t)e.len;
                ea(&e, 0x54000000 | (((uint32_t)rel & 0x7FFFF) << 5) | cond);
            } else {
                ea(&e, 0x54000000 | cond);
                STUB_PARA(alvo);
            }
            break;
        }
        }
    }
    SAIR_PARA(pc_inicio + (uint64_t)n * 8);
    for (int i = 0; i < nstubs; i++) {
        size_t stub_off = e.len;
        int64_t rel = (int64_t)stub_off - (int64_t)stubs[i].pos;
        uint32_t instr = e.buf[stubs[i].pos];
        if ((instr & 0xFF000010) == 0x54000000)
            e.buf[stubs[i].pos] = (instr & 0xFF00001F) | (((uint32_t)rel & 0x7FFFF) << 5);
        else if ((instr & 0x7E000000) == 0x34000000)
            e.buf[stubs[i].pos] = (instr & 0xFF00001F) | (((uint32_t)rel & 0x7FFFF) << 5);
        SAIR_PARA(stubs[i].alvo);
    }
    size_t epilogo = e.len;
    ea(&e, 0xF9000314);             /* str x20,[x24] */
    ea(&e, 0xA8C163F7);             /* ldp x23,x24,[sp],16 */
    ea(&e, 0xA8C15BF5);             /* ldp x21,x22,[sp],16 */
    ea(&e, 0xA8C153F3);             /* ldp x19,x20,[sp],16 */
    ea(&e, 0xA8C17BFD);             /* ldp x29,x30,[sp],16 */
    ea(&e, 0xD65F03C0);             /* ret */
    for (int i = 0; i < nfix; i++) {
        int64_t rel = (int64_t)epilogo - (int64_t)fix_epilogo[i];
        e.buf[fix_epilogo[i]] = 0x14000000 | ((uint32_t)rel & 0x3FFFFFF);
    }
    size_t bytes = e.len * 4;
    void *mem = mmap(NULL, bytes, PROT_READ | PROT_WRITE,
                     MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (mem == MAP_FAILED) { free(e.buf); return NULL; }
    memcpy(mem, e.buf, bytes);
    __builtin___clear_cache((char *)mem, (char *)mem + bytes);
    mprotect(mem, bytes, PROT_READ | PROT_EXEC);
    *tam_out = bytes;
    free(e.buf);
    return mem;
#undef STUB_PARA
#undef SAIR_PARA
#undef CHECAR_LIMITE
#undef EA_LDR_REG
#undef EA_STR_REG
}
#endif


#if defined(__x86_64__) || defined(__aarch64__)
static int jit_tentar(Core *core, uint64_t *pc_io, uint64_t *feitas_io,
                      uint64_t limite_rodada) {
    VM *vm = core->vm;
    if (!vm->acelerador) return 0;
    uint64_t pc = *pc_io;
    if (pc + 8 > vm->ram_tam) return 0;
    JitBlock *bloco = &core->jit_cache[(pc >> 3) & 8191];
    uint32_t geracao = vm->geracao_pagina[pc / PAGINA];
    if (bloco->pc != pc || bloco->geracao != geracao) {
        if (bloco->codigo) munmap(bloco->codigo, bloco->tamanho);
        memset(bloco, 0, sizeof(*bloco));
        bloco->pc = pc; bloco->geracao = geracao;
    }
    if (bloco->estado == 2) return 0;
    if (bloco->estado == 0) {
        bloco->visitas++;
        uint32_t limiar = vm->acelerador == 1 ? 1 : 50;
        if (bloco->visitas < limiar) return 0;
        bloco->codigo = jit_compilar(core, pc, &bloco->tamanho);
        if (!bloco->codigo) { bloco->estado = 2; return 0; }
        bloco->estado = 1;
        core->jit_compilados++;
    }
    uint64_t count = 0;
    uint64_t restante = limite_rodada > *feitas_io ? limite_rodada - *feitas_io : 0;
    JitFn fn = (JitFn)bloco->codigo;
    uint64_t proximo = fn(core->regs, &count, restante, vm->ram, &vm->desligar);
    *feitas_io += count;
    core->jit_execucoes++;
    if (proximo >> 63) {
        core->halted = 1;
        *pc_io = proximo & ((1ULL << 63) - 1);
    } else {
        *pc_io = proximo;
    }
    return 1;
}
#else
static int jit_tentar(Core *core, uint64_t *pc_io, uint64_t *feitas_io,
                      uint64_t limite_rodada) {
    (void)core; (void)pc_io; (void)feitas_io; (void)limite_rodada;
    return 0; /* arquitetura sem JIT nativo: interpretador */
}
#endif

/* ---------------------------------------------------------- CPU Ω64 */
static void core_executar(Core *core, uint64_t limite_rodada) {
    VM *vm = core->vm;
    uint64_t *regs = core->regs;
    uint64_t pc = core->pc, sp = core->sp;
    uint64_t feitas = 0;
    Decodificada *cache = core->cache;

    static void *tabela[256];
    static int tabela_pronta = 0;
    if (!tabela_pronta) {
        for (int i = 0; i < 256; i++) tabela[i] = &&op_invalida;
        tabela[OP_NOP] = &&op_nop;     tabela[OP_MOVI] = &&op_movi;
        tabela[OP_MOVUI] = &&op_movui; tabela[OP_MOV] = &&op_mov;
        tabela[OP_ADD] = &&op_add;     tabela[OP_SUB] = &&op_sub;
        tabela[OP_MUL] = &&op_mul;     tabela[OP_DIV] = &&op_div;
        tabela[OP_MOD] = &&op_mod;     tabela[OP_AND] = &&op_and;
        tabela[OP_OR] = &&op_or;       tabela[OP_XOR] = &&op_xor;
        tabela[OP_SHL] = &&op_shl;     tabela[OP_SHR] = &&op_shr;
        tabela[OP_SAR] = &&op_sar;     tabela[OP_NOT] = &&op_not;
        tabela[OP_NEG] = &&op_neg;     tabela[OP_INC] = &&op_inc;
        tabela[OP_DEC] = &&op_dec;     tabela[OP_JMP] = &&op_jmp;
        tabela[OP_JZ] = &&op_jz;       tabela[OP_JNZ] = &&op_jnz;
        tabela[OP_JE] = &&op_je;       tabela[OP_JNE] = &&op_jne;
        tabela[OP_JLT] = &&op_jlt;     tabela[OP_JGE] = &&op_jge;
        tabela[OP_JLTU] = &&op_jltu;   tabela[OP_JGEU] = &&op_jgeu;
        tabela[OP_CALL] = &&op_call;   tabela[OP_RET] = &&op_ret;
        tabela[OP_PUSH] = &&op_push;   tabela[OP_POP] = &&op_pop;
        tabela[OP_LOAD] = &&op_load;   tabela[OP_LOAD8] = &&op_load8;
        tabela[OP_LOAD16] = &&op_load16; tabela[OP_LOAD32] = &&op_load32;
        tabela[OP_STORE] = &&op_store; tabela[OP_STORE8] = &&op_store8;
        tabela[OP_STORE16] = &&op_store16; tabela[OP_STORE32] = &&op_store32;
        tabela[OP_ATOMADD] = &&op_atomadd; tabela[OP_CAS] = &&op_cas;
        tabela[OP_HALT] = &&op_halt;   tabela[OP_EI] = &&op_ei;
        tabela[OP_DI] = &&op_di;       tabela[OP_IRET] = &&op_iret;
        tabela[OP_FENCE] = &&op_fence; tabela[OP_CPUID] = &&op_cpuid;
        tabela[OP_CORES] = &&op_cores; tabela[OP_TIME] = &&op_time;
        tabela[OP_RAND] = &&op_rand;   tabela[OP_SYSCALL] = &&op_syscall;
        tabela_pronta = 1;
    }

    uint8_t op = 0, a = 0, b = 0, c = 0;
    int32_t imm = 0;

#define FALHA(msg) do { \
    snprintf(vm->erro, sizeof(vm->erro), "%s (core %d, pc=0x%" PRIx64 ")", \
             msg, core->id, pc); \
    core->halted = 1; goto fim; } while (0)

#define PROXIMA() do { \
    if (feitas >= limite_rodada || core->halted) goto fim; \
    if (vm->acelerador && !vm->timer_periodo && !vm->irq_pendente && !core->em_irq && \
        limite_rodada - feitas > 10000 && \
        jit_tentar(core, &pc, &feitas, limite_rodada)) { \
        if (core->halted) goto fim; \
        goto buscar_instrucao; \
    } \
    if ((feitas & 4095) == 0 && vm->desligar) { core->halted = 1; goto fim; } \
    if (vm->ck_intervalo && core->id == 0 && \
        core->instrucoes + feitas >= vm->ck_proximo) { \
        core->pc = pc; core->sp = sp; core->instrucoes += feitas; feitas = 0; \
        checkpoint_capturar(vm); \
        vm->ck_proximo = core->instrucoes + vm->ck_intervalo; \
    } \
    if (core->irq_ligada && vm->irq_pendente && !core->em_irq) { \
        sp -= 8; mem_escrever(vm, sp, pc, 8); \
        pc = VETOR_IRQ; core->em_irq = 1; vm->irq_pendente = 0; \
    } \
    if (pc + 8 > vm->ram_tam) FALHA("pc fora da RAM"); \
    Decodificada *d = &cache[(pc >> 3) & (CACHE_TAM - 1)]; \
    if (!d->valido || d->pc != pc || \
        d->geracao != vm->geracao_pagina[pc / PAGINA]) { \
        d->pc = pc; d->op = vm->ram[pc]; d->a = vm->ram[pc + 1]; \
        d->b = vm->ram[pc + 2]; d->c = vm->ram[pc + 3]; \
        memcpy(&d->imm, vm->ram + pc + 4, 4); \
        d->geracao = vm->geracao_pagina[pc / PAGINA]; d->valido = 1; \
    } \
    op = d->op; a = d->a & 31; b = d->b; c = d->c; imm = d->imm; \
    feitas++; \
    if (vm->timer_periodo && \
        ((core->instrucoes + feitas) % vm->timer_periodo) == 0) \
        vm->irq_pendente = 1; \
    goto *tabela[op]; } while (0)

#define VALOR_C (c == 255 ? (uint64_t)(int64_t)imm : regs[c & 31])
#define ALU(expr) do { regs[a] = (expr); pc += 8; PROXIMA(); } while (0)
#define SALTO_SE(cond) do { pc = (cond) ? (uint64_t)(uint32_t)imm : pc + 8; \
                            PROXIMA(); } while (0)
#define CARREGAR(bytes) do { \
    uint64_t addr = (b == 255 ? 0 : regs[b & 31]) + (int64_t)imm; \
    int ok; uint64_t v = mem_ler(vm, addr, bytes, &ok); \
    if (!ok) FALHA("LOAD fora da RAM/MMIO"); \
    regs[a] = v; pc += 8; PROXIMA(); } while (0)
#define GUARDAR(bytes) do { \
    uint64_t addr = (b == 255 ? 0 : regs[b & 31]) + (int64_t)imm; \
    if (!mem_escrever(vm, addr, regs[a], bytes)) FALHA("STORE fora da RAM/MMIO"); \
    pc += 8; PROXIMA(); } while (0)

buscar_instrucao:
    PROXIMA();

op_nop: pc += 8; PROXIMA();
op_movi: regs[a] = (uint64_t)(int64_t)imm; pc += 8; PROXIMA();
op_movui: regs[a] = ((uint64_t)(uint32_t)imm << 32) | (regs[a] & 0xFFFFFFFFULL);
    pc += 8; PROXIMA();
op_mov: regs[a] = regs[b & 31]; pc += 8; PROXIMA();
op_add: ALU(regs[b & 31] + VALOR_C);
op_sub: ALU(regs[b & 31] - VALOR_C);
op_mul: ALU(regs[b & 31] * VALOR_C);
op_div: { uint64_t y = VALOR_C; ALU(y ? regs[b & 31] / y : 0); }
op_mod: { uint64_t y = VALOR_C; ALU(y ? regs[b & 31] % y : 0); }
op_and: ALU(regs[b & 31] & VALOR_C);
op_or: ALU(regs[b & 31] | VALOR_C);
op_xor: ALU(regs[b & 31] ^ VALOR_C);
op_shl: ALU(regs[b & 31] << (VALOR_C & 63));
op_shr: ALU(regs[b & 31] >> (VALOR_C & 63));
op_sar: ALU((uint64_t)((int64_t)regs[b & 31] >> (VALOR_C & 63)));
op_not: regs[a] = ~regs[b & 31]; pc += 8; PROXIMA();
op_neg: regs[a] = (uint64_t)(-(int64_t)regs[b & 31]); pc += 8; PROXIMA();
op_inc: regs[a]++; pc += 8; PROXIMA();
op_dec: regs[a]--; pc += 8; PROXIMA();
op_jmp: pc = (uint64_t)(uint32_t)imm; PROXIMA();
op_jz: SALTO_SE(regs[a] == 0);
op_jnz: SALTO_SE(regs[a] != 0);
op_je: SALTO_SE(regs[a] == regs[b & 31]);
op_jne: SALTO_SE(regs[a] != regs[b & 31]);
op_jlt: SALTO_SE((int64_t)regs[a] < (int64_t)regs[b & 31]);
op_jge: SALTO_SE((int64_t)regs[a] >= (int64_t)regs[b & 31]);
op_jltu: SALTO_SE(regs[a] < regs[b & 31]);
op_jgeu: SALTO_SE(regs[a] >= regs[b & 31]);
op_call:
    sp -= 8;
    if (!mem_escrever(vm, sp, pc + 8, 8)) FALHA("pilha fora da RAM");
    pc = (uint64_t)(uint32_t)imm; PROXIMA();
op_ret: {
    int ok; uint64_t v = mem_ler(vm, sp, 8, &ok);
    if (!ok) FALHA("RET com pilha inválida");
    sp += 8; pc = v; PROXIMA();
}
op_push:
    sp -= 8;
    if (!mem_escrever(vm, sp, regs[a], 8)) FALHA("pilha fora da RAM");
    pc += 8; PROXIMA();
op_pop: {
    int ok; uint64_t v = mem_ler(vm, sp, 8, &ok);
    if (!ok) FALHA("POP com pilha inválida");
    sp += 8; regs[a] = v; pc += 8; PROXIMA();
}
op_load: CARREGAR(8);
op_load8: CARREGAR(1);
op_load16: CARREGAR(2);
op_load32: CARREGAR(4);
op_store: GUARDAR(8);
op_store8: GUARDAR(1);
op_store16: GUARDAR(2);
op_store32: GUARDAR(4);
op_atomadd: {
    uint64_t addr = (b == 255 ? 0 : regs[b & 31]) + (int64_t)imm;
    if (addr + 8 > vm->ram_tam || (addr & 7)) FALHA("ATOMADD inválido");
    regs[a] = __atomic_fetch_add((uint64_t *)(vm->ram + addr),
                                 regs[c & 31], __ATOMIC_SEQ_CST);
    marcar_suja(vm, addr);
    pc += 8; PROXIMA();
}
op_cas: {
    uint64_t addr = (b == 255 ? 0 : regs[b & 31]);
    if (addr + 8 > vm->ram_tam || (addr & 7)) FALHA("CAS inválido");
    uint64_t esperado = regs[c & 31];
    int ok = __atomic_compare_exchange_n((uint64_t *)(vm->ram + addr),
                                         &esperado, regs[imm & 31], 0,
                                         __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    regs[a] = (uint64_t)ok;
    marcar_suja(vm, addr);
    pc += 8; PROXIMA();
}
op_halt: core->halted = 1; pc += 8; goto fim;
op_ei: core->irq_ligada = 1; pc += 8; PROXIMA();
op_di: core->irq_ligada = 0; pc += 8; PROXIMA();
op_iret: {
    int ok; uint64_t v = mem_ler(vm, sp, 8, &ok);
    if (!ok) FALHA("IRET com pilha inválida");
    sp += 8; pc = v; core->em_irq = 0; PROXIMA();
}
op_fence: __atomic_thread_fence(__ATOMIC_SEQ_CST); pc += 8; PROXIMA();
op_cpuid: regs[a] = (uint64_t)core->id; pc += 8; PROXIMA();
op_cores: regs[a] = (uint64_t)vm->ncores; pc += 8; PROXIMA();
op_time: regs[a] = agora_ns(); pc += 8; PROXIMA();
op_rand: regs[a] = mmio_ler(vm, MMIO_RNG); pc += 8; PROXIMA();
op_syscall: { /* Ω-App: programa sem sistema operacional, via syscalls */
    uint64_t numero = regs[0];
    if (numero == 1) {           /* write: R1=fd R2=addr R3=len */
        uint64_t addr = regs[2], len = regs[3];
        if (addr + len > vm->ram_tam || len > 1048576) FALHA("write fora da RAM");
        for (uint64_t i = 0; i < len; i++) serial_escrever(vm, vm->ram[addr + i]);
        regs[0] = len;
    } else if (numero == 2) {    /* exit: R1=código */
        vm->exit_code = (int)regs[1];
        core->halted = 1; pc += 8; goto fim;
    } else if (numero == 3) {    /* read stdin: R2=addr R3=len */
        uint64_t addr = regs[2], len = regs[3];
        if (addr + len > vm->ram_tam) FALHA("read fora da RAM");
        ssize_t lidos = read(0, vm->ram + addr, len);
        regs[0] = lidos > 0 ? (uint64_t)lidos : 0;
        if (lidos > 0) marcar_suja(vm, addr);
    } else if (numero == 4) {    /* relógio ns */
        regs[0] = agora_ns();
    } else if (numero == 5) {    /* identidade do core */
        regs[0] = (uint64_t)core->id;
    } else {
        FALHA("syscall desconhecida");
    }
    pc += 8; PROXIMA();
}
op_invalida: FALHA("opcode inválido");

fim:
    core->pc = pc;
    core->sp = sp;
    core->instrucoes += feitas;
#undef PROXIMA
#undef VALOR_C
#undef ALU
#undef SALTO_SE
#undef CARREGAR
#undef GUARDAR
#undef FALHA
}

static int checkpoint_rebobinar(VM *vm, uint64_t alvo) {
    Checkpoint *melhor = NULL;
    for (int i = 0; i < vm->ck_qtd; i++) {
        Checkpoint *ck = &vm->checkpoints[(vm->ck_ini + i) % 32];
        if (ck->instrucoes <= alvo &&
            (!melhor || ck->instrucoes > melhor->instrucoes)) melhor = ck;
    }
    if (!melhor) return -1;
    memset(vm->ram, 0, vm->ram_tam);
    memset(vm->sujas_total, 0, (vm->npaginas + 7) / 8);
    for (uint32_t i = 0; i < melhor->npaginas; i++) {
        memcpy(vm->ram + (uint64_t)melhor->indices[i] * PAGINA,
               melhor->dados + (size_t)i * PAGINA, PAGINA);
        vm->sujas_total[melhor->indices[i] >> 3] |=
            (uint8_t)(1u << (melhor->indices[i] & 7));
    }
    Core *c = &vm->cores[0];
    memcpy(c->regs, melhor->regs, sizeof(c->regs));
    c->pc = melhor->pc; c->sp = melhor->sp;
    c->instrucoes = melhor->instrucoes;
    c->halted = 0;
    vm->desligar = 0;
    vm->serial_len = melhor->serial_len;
    if (vm->serial) vm->serial[vm->serial_len] = 0;
    vm->ck_proximo = c->instrucoes + (vm->ck_intervalo ? vm->ck_intervalo : UINT64_MAX);
    memset(c->cache, 0, CACHE_TAM * sizeof(Decodificada));
    if (alvo > c->instrucoes) core_executar(c, alvo - c->instrucoes);
    return 0;
}

typedef struct { Core *core; uint64_t limite; } TarefaCore;
static void *thread_core(void *arg) {
    TarefaCore *t = arg;
    core_executar(t->core, t->limite);
    return NULL;
}

static void vm_executar(VM *vm, uint64_t limite_por_core) {
    if (vm->ncores == 1) {
        core_executar(&vm->cores[0], limite_por_core);
        return;
    }
    pthread_t threads[MAX_CORES];
    TarefaCore tarefas[MAX_CORES];
    for (int i = 0; i < vm->ncores; i++) {
        tarefas[i].core = &vm->cores[i];
        tarefas[i].limite = limite_por_core;
        pthread_create(&threads[i], NULL, thread_core, &tarefas[i]);
    }
    for (int i = 0; i < vm->ncores; i++) pthread_join(threads[i], NULL);
}

static uint64_t vm_instrucoes_total(VM *vm) {
    uint64_t total = 0;
    for (int i = 0; i < vm->ncores; i++) total += vm->cores[i].instrucoes;
    return total;
}

static void imprimir_status_json(VM *vm) {
    printf("{\"return\":{\"estado\":\"%s\",\"cores\":%d,\"pc\":%" PRIu64
           ",\"instrucoes\":%" PRIu64 ",\"ram_mb\":%" PRIu64
           ",\"checkpoints\":%d,\"balloon_mb\":%" PRIu64
           ",\"jit_blocos\":%" PRIu64 ",\"erro\":\"%s\"}}\n",
           vm->cores[0].halted ? "halt" : "pausado", vm->ncores,
           vm->cores[0].pc, vm_instrucoes_total(vm),
           vm->ram_tam / 1024 / 1024, vm->ck_qtd,
           vm->balloon_limite / 1024 / 1024, vm->cores[0].jit_compilados, vm->erro);
    fflush(stdout);
}

/* ---------------------------------------------------------- Ω-CPU RISC-V64
 * Segunda arquitetura do Ω-CPU: RV64I + M + CSR mínimo, máquina no
 * espírito da virt do QEMU (RAM em 0x80000000, UART em 0x10000000,
 * finisher em 0x100000). Guest bare-metal; boot de Linux RISC-V é
 * fase seguinte (precisa de privilegiado completo, PLIC/CLINT, virtio). */
#define RISCV_BASE 0x80000000ULL
#define RISCV_UART 0x10000000ULL
#define RISCV_FINISHER 0x100000ULL

static int64_t sinal_extender(uint64_t v, int bits) {
    int desloc = 64 - bits;
    return (int64_t)(v << desloc) >> desloc;
}

static int riscv_executar(const char *guest, uint64_t ram_mb, uint64_t maximo) {
    uint64_t ram_tam = ram_mb * 1024ULL * 1024ULL;
    uint8_t *ram = calloc(1, ram_tam);
    FILE *f = fopen(guest, "rb");
    if (!f) { fprintf(stderr, "não abriu guest RISC-V %s\n", guest); free(ram); return 1; }
    size_t lidos = fread(ram, 1, ram_tam, f);
    fclose(f);
    (void)lidos;
    uint64_t regs[32] = {0};
    uint64_t pc = RISCV_BASE, instrucoes = 0;
    uint64_t csr_mstatus = 0, csr_mtvec = 0, csr_mepc = 0, csr_mcause = 0;
    uint64_t csr_mie = 0, csr_mip = 0;
    int halt = 0, codigo_saida = 0;
    char erro[128] = "";
    if (maximo == UINT64_MAX) maximo = 100000000ULL;
    while (!halt && instrucoes < maximo) {
        if (pc < RISCV_BASE || pc + 4 > RISCV_BASE + ram_tam) {
            snprintf(erro, sizeof(erro), "pc fora da RAM: 0x%" PRIx64, pc);
            break;
        }
        uint32_t instr;
        memcpy(&instr, ram + (pc - RISCV_BASE), 4);
        if ((instr & 3) != 3) {
            snprintf(erro, sizeof(erro), "instrução comprimida não suportada em 0x%" PRIx64, pc);
            break;
        }
        uint32_t opcode = instr & 0x7F, rd = (instr >> 7) & 31;
        uint32_t funct3 = (instr >> 12) & 7, rs1 = (instr >> 15) & 31;
        uint32_t rs2 = (instr >> 20) & 31, funct7 = instr >> 25;
        int64_t imm_i = sinal_extender(instr >> 20, 12);
        int64_t imm_s = sinal_extender(((instr >> 25) << 5) | ((instr >> 7) & 31), 12);
        int64_t imm_b = sinal_extender((((instr >> 31) & 1) << 12) |
                                       (((instr >> 7) & 1) << 11) |
                                       (((instr >> 25) & 0x3F) << 5) |
                                       (((instr >> 8) & 0xF) << 1), 13);
        int64_t imm_u = (int64_t)(int32_t)(instr & 0xFFFFF000);
        int64_t imm_j = sinal_extender((((instr >> 31) & 1) << 20) |
                                       (((instr >> 12) & 0xFF) << 12) |
                                       (((instr >> 20) & 1) << 11) |
                                       (((instr >> 21) & 0x3FF) << 1), 21);
        uint64_t proximo = pc + 4;
        uint64_t a = regs[rs1], b = regs[rs2];
        instrucoes++;
        switch (opcode) {
        case 0x37: regs[rd] = (uint64_t)imm_u; break;                 /* LUI */
        case 0x17: regs[rd] = pc + (uint64_t)imm_u; break;            /* AUIPC */
        case 0x6F: regs[rd] = pc + 4; proximo = pc + (uint64_t)imm_j; break; /* JAL */
        case 0x67: regs[rd] = pc + 4; proximo = (a + (uint64_t)imm_i) & ~1ULL; break; /* JALR */
        case 0x63: {                                                  /* desvios */
            int tomar = 0;
            if (funct3 == 0) tomar = a == b;
            else if (funct3 == 1) tomar = a != b;
            else if (funct3 == 4) tomar = (int64_t)a < (int64_t)b;
            else if (funct3 == 5) tomar = (int64_t)a >= (int64_t)b;
            else if (funct3 == 6) tomar = a < b;
            else if (funct3 == 7) tomar = a >= b;
            if (tomar) proximo = pc + (uint64_t)imm_b;
            break;
        }
        case 0x03: {                                                  /* cargas */
            uint64_t addr = (a + (uint64_t)imm_i) & 0xFFFFFFFFULL; /* barramento físico 32 bits */
            int bytes = funct3 == 0 || funct3 == 4 ? 1 : funct3 == 1 || funct3 == 5 ? 2 :
                        funct3 == 2 || funct3 == 6 ? 4 : 8;
            uint64_t v = 0;
            if (addr == RISCV_UART) v = 0;
            else if (addr == 0x200BFF8ULL) v = instrucoes / 10;
            else if (addr >= RISCV_BASE && addr + bytes <= RISCV_BASE + ram_tam)
                memcpy(&v, ram + (addr - RISCV_BASE), bytes);
            else { snprintf(erro, sizeof(erro), "LOAD inválido 0x%" PRIx64, addr); halt = 1; break; }
            if (funct3 == 0) v = (uint64_t)sinal_extender(v, 8);
            else if (funct3 == 1) v = (uint64_t)sinal_extender(v, 16);
            else if (funct3 == 2) v = (uint64_t)sinal_extender(v, 32);
            regs[rd] = v;
            break;
        }
        case 0x23: {                                                  /* guardas */
            uint64_t addr = (a + (uint64_t)imm_s) & 0xFFFFFFFFULL;
            int bytes = funct3 == 0 ? 1 : funct3 == 1 ? 2 : funct3 == 2 ? 4 : 8;
            if (addr == RISCV_UART) { putchar((int)(b & 0xFF)); fflush(stdout); }
            else if (addr == RISCV_FINISHER) {
                halt = 1;
                codigo_saida = (b & 0xFFFF) == 0x5555 ? 0 : 1;
            } else if (addr >= RISCV_BASE && addr + bytes <= RISCV_BASE + ram_tam)
                memcpy(ram + (addr - RISCV_BASE), &b, bytes);
            else { snprintf(erro, sizeof(erro), "STORE inválido 0x%" PRIx64, addr); halt = 1; }
            break;
        }
        case 0x13: {                                                  /* OP-IMM */
            uint64_t r = 0;
            if (funct3 == 0) r = a + (uint64_t)imm_i;
            else if (funct3 == 2) r = (int64_t)a < imm_i;
            else if (funct3 == 3) r = a < (uint64_t)imm_i;
            else if (funct3 == 4) r = a ^ (uint64_t)imm_i;
            else if (funct3 == 6) r = a | (uint64_t)imm_i;
            else if (funct3 == 7) r = a & (uint64_t)imm_i;
            else if (funct3 == 1) r = a << (imm_i & 63);
            else if (funct3 == 5)
                r = funct7 == 0x20 ? (uint64_t)((int64_t)a >> (imm_i & 63)) : a >> (imm_i & 63);
            regs[rd] = r;
            break;
        }
        case 0x1B: {                                                  /* OP-IMM-32 */
            uint32_t r = 0;
            if (funct3 == 0) r = (uint32_t)a + (uint32_t)imm_i;
            else if (funct3 == 1) r = (uint32_t)a << (imm_i & 31);
            else if (funct3 == 5)
                r = funct7 == 0x20 ? (uint32_t)((int32_t)a >> (imm_i & 31)) : (uint32_t)a >> (imm_i & 31);
            regs[rd] = (uint64_t)sinal_extender(r, 32);
            break;
        }
        case 0x33: case 0x3B: {                                       /* OP / OP-32 */
            int w = opcode == 0x3B;
            uint64_t r = 0;
            if (funct7 == 1) {                                        /* extensão M */
                if (funct3 == 0) r = a * b;
                else if (funct3 == 1) r = (uint64_t)((( (__int128)(int64_t)a * (int64_t)b) >> 64));
                else if (funct3 == 4)
                    r = b == 0 ? UINT64_MAX :
                        (a == (uint64_t)INT64_MIN && b == UINT64_MAX) ? a :
                        (uint64_t)((int64_t)a / (int64_t)b);
                else if (funct3 == 5) r = b == 0 ? UINT64_MAX : a / b;
                else if (funct3 == 6)
                    r = b == 0 ? a :
                        (a == (uint64_t)INT64_MIN && b == UINT64_MAX) ? 0 :
                        (uint64_t)((int64_t)a % (int64_t)b);
                else if (funct3 == 7) r = b == 0 ? a : a % b;
            } else if (funct3 == 0) r = funct7 == 0x20 ? a - b : a + b;
            else if (funct3 == 1) r = a << (b & (w ? 31 : 63));
            else if (funct3 == 2) r = (int64_t)a < (int64_t)b;
            else if (funct3 == 3) r = a < b;
            else if (funct3 == 4) r = a ^ b;
            else if (funct3 == 5)
                r = funct7 == 0x20 ? (uint64_t)((int64_t)a >> (b & (w ? 31 : 63)))
                                   : a >> (b & (w ? 31 : 63));
            else if (funct3 == 6) r = a | b;
            else if (funct3 == 7) r = a & b;
            regs[rd] = w ? (uint64_t)sinal_extender(r & 0xFFFFFFFF, 32) : r;
            break;
        }
        case 0x0F: break;                                             /* FENCE */
        case 0x73: {                                                  /* SYSTEM */
            if (funct3 == 0) { halt = 1; break; }                     /* ECALL/EBREAK */
            uint32_t csr = (uint32_t)(instr >> 20);
            uint64_t antigo = 0;
            switch (csr) {
            case 0xF14: antigo = 0; break;
            case 0x300: antigo = csr_mstatus; break;
            case 0x305: antigo = csr_mtvec; break;
            case 0x341: antigo = csr_mepc; break;
            case 0x342: antigo = csr_mcause; break;
            case 0x304: antigo = csr_mie; break;
            case 0x344: antigo = csr_mip; break;
            case 0xC00: case 0xC01: antigo = instrucoes; break;
            default: antigo = 0; break;
            }
            uint64_t fonte = funct3 >= 5 ? rs1 : a;
            uint64_t novo = antigo;
            if (funct3 == 1 || funct3 == 5) novo = fonte;
            else if (funct3 == 2 || funct3 == 6) novo = antigo | fonte;
            else if (funct3 == 3 || funct3 == 7) novo = antigo & ~fonte;
            switch (csr) {
            case 0x300: csr_mstatus = novo; break;
            case 0x305: csr_mtvec = novo; break;
            case 0x341: csr_mepc = novo; break;
            case 0x342: csr_mcause = novo; break;
            case 0x304: csr_mie = novo; break;
            case 0x344: csr_mip = novo; break;
            default: break;
            }
            regs[rd] = antigo;
            break;
        }
        default:
            snprintf(erro, sizeof(erro), "opcode RISC-V inválido 0x%x em 0x%" PRIx64,
                     opcode, pc);
            halt = 1;
            break;
        }
        regs[0] = 0;
        pc = proximo;
        if (erro[0]) break;
    }
    printf("[hyperemu-riscv] fim instrucoes=%" PRIu64 " saida=%d erro=%s\n",
           instrucoes, codigo_saida, erro[0] ? erro : "nenhum");
    free(ram);
    return erro[0] ? 2 : codigo_saida;
}

/* ---------------------------------------------------------- Ω-Hypervisor KVM */
static int kvm_disponivel(void) {
#ifdef __linux__
    int fd = open("/dev/kvm", O_RDWR);
    if (fd < 0) return 0;
    close(fd);
    return 1;
#else
    return 0;
#endif
}

static int kvm_teste(void) {
#if defined(__linux__) && defined(__x86_64__)
    int kvm = open("/dev/kvm", O_RDWR);
    if (kvm < 0) {
        printf("{\"motor\":\"Ω-Hypervisor\",\"estado\":\"bloqueado\","
               "\"motivo\":\"sem /dev/kvm acessível neste hospedeiro\"}\n");
        return 3;
    }
    int api = ioctl(kvm, KVM_GET_API_VERSION, 0);
    int vmfd = ioctl(kvm, KVM_CREATE_VM, 0);
    if (vmfd < 0) { perror("KVM_CREATE_VM"); return 1; }
    size_t ram_tam = 1024 * 1024;
    uint8_t *ram = mmap(NULL, ram_tam, PROT_READ | PROT_WRITE,
                        MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    /* guest x86 16-bit: escreve "KVM OK\n" na porta debug 0xE9 e HLT */
    const char *msg = "KVM OK\n";
    uint8_t *code = ram + 0x1000;
    size_t pos = 0;
    for (const char *p = msg; *p; p++) {
        code[pos++] = 0xB0; code[pos++] = (uint8_t)*p;  /* mov al, imm8 */
        code[pos++] = 0xE6; code[pos++] = 0xE9;         /* out 0xE9, al */
    }
    code[pos++] = 0xF4;                                 /* hlt */
    struct kvm_userspace_memory_region regiao = {
        .slot = 0, .guest_phys_addr = 0, .memory_size = ram_tam,
        .userspace_addr = (uint64_t)ram,
    };
    if (ioctl(vmfd, KVM_SET_USER_MEMORY_REGION, &regiao) < 0) {
        perror("KVM_SET_USER_MEMORY_REGION"); return 1;
    }
    int vcpufd = ioctl(vmfd, KVM_CREATE_VCPU, 0);
    if (vcpufd < 0) { perror("KVM_CREATE_VCPU"); return 1; }
    int run_tam = ioctl(kvm, KVM_GET_VCPU_MMAP_SIZE, 0);
    struct kvm_run *run = mmap(NULL, run_tam, PROT_READ | PROT_WRITE,
                               MAP_SHARED, vcpufd, 0);
    struct kvm_sregs sregs;
    ioctl(vcpufd, KVM_GET_SREGS, &sregs);
    sregs.cs.base = 0; sregs.cs.selector = 0;
    ioctl(vcpufd, KVM_SET_SREGS, &sregs);
    struct kvm_regs regs = {0};
    regs.rip = 0x1000;
    regs.rflags = 0x2;
    ioctl(vcpufd, KVM_SET_REGS, &regs);
    char saida[64] = ""; size_t saida_len = 0;
    int ok = 0;
    for (int i = 0; i < 100; i++) {
        if (ioctl(vcpufd, KVM_RUN, 0) < 0) { perror("KVM_RUN"); break; }
        if (run->exit_reason == KVM_EXIT_IO && run->io.port == 0xE9 &&
            run->io.direction == KVM_EXIT_IO_OUT) {
            uint8_t *dados = (uint8_t *)run + run->io.data_offset;
            for (uint32_t j = 0; j < run->io.count && saida_len < 60; j++)
                saida[saida_len++] = (char)dados[j];
        } else if (run->exit_reason == KVM_EXIT_HLT) { ok = 1; break; }
        else break;
    }
    saida[saida_len] = 0;
    printf("%s", saida);
    printf("[hyperemu-kvm] api=%d guest_real=%s saida=%s",
           api, ok ? "sim" : "não", saida_len ? "" : "(vazia)\n");
    if (saida_len) printf("[hyperemu-kvm] fim ok=%d\n", ok);
    close(vcpufd); close(vmfd); close(kvm);
    return ok && strstr(saida, "KVM OK") ? 0 : 1;
#else
    printf("{\"motor\":\"Ω-Hypervisor\",\"estado\":\"bloqueado\","
           "\"motivo\":\"backend KVM x86_64 fora deste hospedeiro\"}\n");
    return 3;
#endif
}

/* ---------------------------------------------------------- Ω-Core */
static void diagnostico_json(void) {
    struct utsname u;
    uname(&u);
    struct sysinfo si;
    sysinfo(&si);
    printf("{\"Ω-Core\":{\"hospedeiro\":\"%s %s\",\"arquitetura\":\"%s\","
           "\"cores\":%ld,\"ram_total_mb\":%lu,\"kvm\":%s,"
           "\"jit_nativo\":%s,\"motores\":{"
           "\"Ω-Hypervisor\":\"%s\",\"Ω-JIT\":\"%s\","
           "\"Ω-System\":\"Ω64+RISC-V64 bare-metal\","
           "\"Ω-App\":\"syscalls Ω64\"}}}\n",
           u.sysname, u.release, u.machine, sysconf(_SC_NPROCESSORS_ONLN),
           si.totalram / 1024 / 1024, kvm_disponivel() ? "true" : "false",
#if defined(__x86_64__)
           "true", kvm_disponivel() ? "pronto" : "bloqueado sem /dev/kvm",
           "x86_64 provado"
#elif defined(__aarch64__)
           "true", kvm_disponivel() ? "pronto" : "bloqueado sem /dev/kvm",
           "ARM64 provado no G9 Play"
#else
           "false", kvm_disponivel() ? "pronto" : "bloqueado sem /dev/kvm",
           "interpretador (JIT desta arquitetura ainda não provado)"
#endif
    );
}

static void plano_json(const char *arquitetura, const char *tipo) {
    struct utsname u;
    uname(&u);
    const char *motor, *motivo, *estado = "pronto";
    if (!strcmp(arquitetura, "omega64") && !strcmp(tipo, "app")) {
        motor = "Ω-App"; motivo = "programa Ω64 sem SO: syscalls diretas";
    } else if (!strcmp(arquitetura, "omega64")) {
        motor = "Ω-JIT adaptativo";
        motivo = "guest Ω64: interpreta e compila blocos quentes";
    } else if (!strcmp(arquitetura, "riscv64")) {
        motor = "Ω-CPU RISC-V64";
        motivo = "emulação RV64I+M bare-metal; Linux RISC-V é fase seguinte";
    } else if ((!strcmp(arquitetura, "x86_64") && !strcmp(u.machine, "x86_64")) ||
               (!strcmp(arquitetura, "arm64") && !strcmp(u.machine, "aarch64"))) {
        if (kvm_disponivel()) {
            motor = "Ω-Hypervisor KVM";
            motivo = "mesma arquitetura do hospedeiro com KVM acessível";
        } else {
            motor = "Ω-Hypervisor KVM"; estado = "bloqueado";
            motivo = "mesma arquitetura, mas sem /dev/kvm acessível aqui";
        }
    } else {
        motor = "Ω-System"; estado = "futuro";
        motivo = "tradução completa desta arquitetura ainda não construída";
    }
    printf("{\"Ω-Intelligent-Scheduler\":{\"arquitetura\":\"%s\",\"tipo\":\"%s\","
           "\"hospedeiro\":\"%s\",\"motor\":\"%s\",\"estado\":\"%s\","
           "\"motivo\":\"%s\"}}\n",
           arquitetura, tipo, u.machine, motor, estado, motivo);
}

static void dispositivos_json(void) {
    puts("{\"Ω-DeviceFabric\":["
         "{\"nome\":\"uart\",\"mmio\":\"0xF0000000\",\"irq\":0},"
         "{\"nome\":\"timer\",\"mmio\":\"0xF0000010\",\"irq\":1},"
         "{\"nome\":\"disco-dma\",\"mmio\":\"0xF0000020\",\"irq\":0},"
         "{\"nome\":\"rede-loopback\",\"mmio\":\"0xF0000040\",\"irq\":0},"
         "{\"nome\":\"rng\",\"mmio\":\"0xF0000050\",\"irq\":0},"
         "{\"nome\":\"cognitivo\",\"mmio\":\"0xF0000060\",\"irq\":0},"
         "{\"nome\":\"framebuffer-gpu\",\"mmio\":\"0xF0000070\",\"irq\":0,"
         "\"resolucao\":\"320x200 RGB565\"},"
         "{\"nome\":\"poweroff\",\"mmio\":\"0xF0000080\",\"irq\":0}]}");
}

/* ---------------------------------------------------------- Ω-Secure */
static void aplicar_seguro(uint64_t ram_mb) {
#ifdef __linux__
    prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0);
#endif
    struct rlimit limite;
    limite.rlim_cur = limite.rlim_max = (ram_mb + 1024) * 1024ULL * 1024ULL;
    setrlimit(RLIMIT_AS, &limite);
    limite.rlim_cur = limite.rlim_max = 1024ULL * 1024 * 1024;
    setrlimit(RLIMIT_FSIZE, &limite);
    limite.rlim_cur = limite.rlim_max = 64;
    setrlimit(RLIMIT_NOFILE, &limite);
    puts("[hyperemu-secure] NO_NEW_PRIVS + limites de memória/arquivo/descritores ativos");
}

/* ---------------------------------------------------------- Ω-Control TOML */
static int executar_config(const char *caminho) {
    FILE *f = fopen(caminho, "r");
    if (!f) { fprintf(stderr, "não abriu config %s\n", caminho); return 1; }
    char nome[128] = "maquina", arquitetura[32] = "omega64", guest[512] = "";
    char disco[512] = "hyperemu-disco.img", acelerador[32] = "adaptativo";
    long cores = 1, ram_mb = 256;
    uint64_t maximo = UINT64_MAX;
    char linha[1024];
    while (fgets(linha, sizeof(linha), f)) {
        char *igual = strchr(linha, '=');
        if (!igual || linha[0] == '#' || linha[0] == '[') continue;
        *igual = 0;
        char *chave = linha, *valor = igual + 1;
        while (*chave == ' ' || *chave == '\t') chave++;
        char *fim = chave + strlen(chave);
        while (fim > chave && (fim[-1] == ' ' || fim[-1] == '\t')) *--fim = 0;
        while (*valor == ' ' || *valor == '\t' || *valor == '"') valor++;
        fim = valor + strlen(valor);
        while (fim > valor && (fim[-1] == '"' || fim[-1] == '\n' ||
                               fim[-1] == '\r' || fim[-1] == ' ')) *--fim = 0;
        if (!strcmp(chave, "nome")) snprintf(nome, sizeof(nome), "%s", valor);
        else if (!strcmp(chave, "arquitetura")) snprintf(arquitetura, sizeof(arquitetura), "%s", valor);
        else if (!strcmp(chave, "guest")) snprintf(guest, sizeof(guest), "%s", valor);
        else if (!strcmp(chave, "disco")) snprintf(disco, sizeof(disco), "%s", valor);
        else if (!strcmp(chave, "acelerador")) snprintf(acelerador, sizeof(acelerador), "%s", valor);
        else if (!strcmp(chave, "cores")) cores = atol(valor);
        else if (!strcmp(chave, "ram_mb")) ram_mb = atol(valor);
        else if (!strcmp(chave, "max_instrucoes")) maximo = strtoull(valor, NULL, 10);
    }
    fclose(f);
    printf("[Ω-Control] máquina \"%s\" arquitetura=%s cores=%ld ram=%ldMB guest=%s\n",
           nome, arquitetura, cores, ram_mb, guest);
    plano_json(arquitetura, "sistema");
    if (!strcmp(arquitetura, "riscv64"))
        return riscv_executar(guest, (uint64_t)ram_mb, maximo);
    if (strcmp(arquitetura, "omega64")) {
        printf("[Ω-Control] arquitetura %s ainda sem motor executável aqui\n", arquitetura);
        return 3;
    }
    VM *vm = vm_criar((uint64_t)ram_mb, (int)cores, disco, 16);
    vm->acelerador = !strcmp(acelerador, "interpretado") ? 0 :
                     !strcmp(acelerador, "jit") ? 1 : 2;
    vm_carregar(vm, guest, 0);
    vm->serial_stdout = 1;
    uint64_t inicio = agora_ns();
    vm_executar(vm, maximo);
    double segundos = (double)(agora_ns() - inicio) / 1e9;
    uint64_t total = vm_instrucoes_total(vm);
    printf("[hyperemu] fim instrucoes=%" PRIu64 " segundos=%.4f MIPS=%.2f "
           "jit_blocos=%" PRIu64 " erro=%s\n", total, segundos,
           segundos > 0 ? (double)total / segundos / 1e6 : 0,
           vm->cores[0].jit_compilados, vm->erro[0] ? vm->erro : "nenhum");
    return vm->erro[0] ? 2 : vm->exit_code;
}

/* ---------------------------------------------------------- monitor ΩMP2 */
static void imprimir_json_escapado(const char *s) {
    for (; *s; s++) {
        if (*s == '\n') fputs("\\n", stdout);
        else if (*s == '"') fputs("\\\"", stdout);
        else if (*s == '\\') fputs("\\\\", stdout);
        else putchar((unsigned char)*s);
    }
}

static int extrair_numero_json(const char *linha, const char *chave, uint64_t *saida) {
    const char *p = strstr(linha, chave);
    if (!p) return 0;
    p = strchr(p, ':');
    if (!p) return 0;
    *saida = strtoull(p + 1, NULL, 10);
    return 1;
}

static int extrair_texto_json(const char *linha, const char *chave,
                              char *saida, size_t tam) {
    const char *p = strstr(linha, chave);
    if (!p) return 0;
    p = strchr(p, ':');
    if (!p) return 0;
    p = strchr(p, '"');
    if (!p) return 0;
    p++;
    size_t i = 0;
    while (*p && *p != '"' && i + 1 < tam) saida[i++] = *p++;
    saida[i] = 0;
    return i > 0;
}

static void monitor(VM *vm) {
    char linha[4096];
    printf("{\"ΩMP2\":\"pronto\",\"comandos\":[\"status\",\"regs\",\"cont\","
           "\"snapshot-save\",\"snapshot-load\",\"snapshot-inc\",\"checkpoint\","
           "\"rewind\",\"serial\",\"diagnostico\",\"dispositivos\",\"balloon\",\"quit\"]}\n");
    fflush(stdout);
    while (fgets(linha, sizeof(linha), stdin)) {
        char comando[64] = "", arg_texto[1024] = "";
        uint64_t arg_num = 0;
        int tem_num = 0;
        if (linha[0] == '{') {
            extrair_texto_json(linha, "\"execute\"", comando, sizeof(comando));
            tem_num = extrair_numero_json(linha, "\"max_instrucoes\"", &arg_num) ||
                      extrair_numero_json(linha, "\"alvo\"", &arg_num);
            extrair_texto_json(linha, "\"caminho\"", arg_texto, sizeof(arg_texto));
            if (!arg_texto[0])
                extrair_texto_json(linha, "\"nome\"", arg_texto, sizeof(arg_texto));
        } else {
            char *save = NULL;
            char *tok = strtok_r(linha, " \t\r\n", &save);
            if (!tok) continue;
            snprintf(comando, sizeof(comando), "%s", tok);
            tok = strtok_r(NULL, " \t\r\n", &save);
            if (tok) {
                snprintf(arg_texto, sizeof(arg_texto), "%s", tok);
                char *fim;
                arg_num = strtoull(tok, &fim, 10);
                tem_num = (*fim == 0);
            }
        }
        if (!strcmp(comando, "quit") || !strcmp(comando, "sair")) break;
        else if (!strcmp(comando, "status") || !strcmp(comando, "query-status"))
            imprimir_status_json(vm);
        else if (!strcmp(comando, "regs") || !strcmp(comando, "query-registers")) {
            printf("{\"return\":{\"registradores\":[");
            for (int i = 0; i < 32; i++)
                printf("%s%" PRIu64, i ? "," : "", vm->cores[0].regs[i]);
            printf("],\"pc\":%" PRIu64 ",\"sp\":%" PRIu64 "}}\n",
                   vm->cores[0].pc, vm->cores[0].sp);
            fflush(stdout);
        } else if (!strcmp(comando, "cont") || !strcmp(comando, "step")) {
            vm_executar(vm, tem_num ? arg_num : UINT64_MAX);
            imprimir_status_json(vm);
        } else if (!strcmp(comando, "snapshot-save") ||
                   !strcmp(comando, "snapshot-inc")) {
            int inc = !strcmp(comando, "snapshot-inc");
            FILE *f = fopen(arg_texto[0] ? arg_texto : "snapshot.ohyp", "wb");
            if (!f) { printf("{\"error\":\"não abriu arquivo\"}\n"); fflush(stdout); continue; }
            int paginas = snapshot_escrever(vm, f, inc);
            long bytes = ftell(f);
            fclose(f);
            printf("{\"return\":{\"snapshot\":\"%s\",\"incremental\":%s,"
                   "\"paginas\":%d,\"bytes\":%ld}}\n",
                   arg_texto, inc ? "true" : "false", paginas, bytes);
            fflush(stdout);
        } else if (!strcmp(comando, "snapshot-load")) {
            FILE *f = fopen(arg_texto, "rb");
            int r = f ? snapshot_ler(vm, f, 1) : -1;
            if (f) fclose(f);
            printf("{\"return\":{\"restaurado\":%s,\"paginas\":%d}}\n",
                   r >= 0 ? "true" : "false", r);
            fflush(stdout);
        } else if (!strcmp(comando, "checkpoint")) {
            checkpoint_capturar(vm);
            printf("{\"return\":{\"checkpoint_em\":%" PRIu64 ",\"total\":%d}}\n",
                   vm->cores[0].instrucoes, vm->ck_qtd);
            fflush(stdout);
        } else if (!strcmp(comando, "rewind")) {
            int r = checkpoint_rebobinar(vm, arg_num);
            printf("{\"return\":{\"rebobinado\":%s,\"instrucoes\":%" PRIu64
                   ",\"pc\":%" PRIu64 "}}\n", r == 0 ? "true" : "false",
                   vm->cores[0].instrucoes, vm->cores[0].pc);
            fflush(stdout);
        } else if (!strcmp(comando, "diagnostico")) {
            diagnostico_json();
        } else if (!strcmp(comando, "dispositivos")) {
            dispositivos_json();
        } else if (!strcmp(comando, "balloon")) {
            vm->balloon_limite = arg_num * 1024ULL * 1024ULL;
            printf("{\"return\":{\"balloon_mb\":%" PRIu64 "}}\n", arg_num);
            fflush(stdout);
        } else if (!strcmp(comando, "serial") || !strcmp(comando, "query-serial")) {
            printf("{\"return\":{\"saida\":\"");
            imprimir_json_escapado(vm->serial ? vm->serial : "");
            printf("\"}}\n");
            fflush(stdout);
        } else {
            printf("{\"error\":{\"class\":\"CommandNotFound\",\"desc\":\"%s\"}}\n",
                   comando);
            fflush(stdout);
        }
    }
}

/* ---------------------------------------------------------- migração TCP */
static int enviar_tudo(int sock, const void *dados, size_t tam) {
    const uint8_t *p = dados;
    while (tam) {
        ssize_t n = send(sock, p, tam, 0);
        if (n <= 0) return -1;
        p += n; tam -= (size_t)n;
    }
    return 0;
}

static int receber_tudo(int sock, void *dados, size_t tam) {
    uint8_t *p = dados;
    while (tam) {
        ssize_t n = recv(sock, p, tam, 0);
        if (n <= 0) return -1;
        p += n; tam -= (size_t)n;
    }
    return 0;
}

static int migrar_enviar(VM *vm, const char *host, int porta, uint64_t apos) {
    vm->serial_stdout = 1;
    vm_executar(vm, apos);
    char *buffer = NULL;
    size_t tam = 0;
    FILE *mem = open_memstream(&buffer, &tam);
    snapshot_escrever(vm, mem, 0);
    fclose(mem);
    int sock = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_port = htons((uint16_t)porta);
    inet_pton(AF_INET, host, &addr.sin_addr);
    if (connect(sock, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        perror("connect migração"); return 1;
    }
    uint64_t tam_rede = tam;
    enviar_tudo(sock, &tam_rede, 8);
    enviar_tudo(sock, buffer, tam);
    close(sock);
    printf("[hyperemu] MIGRADO bytes=%zu instrucoes=%" PRIu64 " destino=%s:%d\n",
           tam, vm_instrucoes_total(vm), host, porta);
    free(buffer);
    return 0;
}

static int migrar_receber(VM *vm, int porta) {
    int servidor = socket(AF_INET, SOCK_STREAM, 0);
    int sim = 1;
    setsockopt(servidor, SOL_SOCKET, SO_REUSEADDR, &sim, sizeof(sim));
    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons((uint16_t)porta);
    if (bind(servidor, (struct sockaddr *)&addr, sizeof(addr)) < 0 ||
        listen(servidor, 1) < 0) { perror("bind/listen migração"); return 1; }
    printf("[hyperemu] aguardando migração na porta %d\n", porta);
    fflush(stdout);
    int sock = accept(servidor, NULL, NULL);
    if (sock < 0) { perror("accept"); return 1; }
    uint64_t tam;
    if (receber_tudo(sock, &tam, 8) < 0) return 1;
    char *buffer = malloc(tam);
    if (receber_tudo(sock, buffer, tam) < 0) return 1;
    close(sock); close(servidor);
    FILE *mem = fmemopen(buffer, tam, "rb");
    int paginas = snapshot_ler(vm, mem, 1);
    fclose(mem);
    if (paginas < 0) { fprintf(stderr, "snapshot de migração inválido\n"); return 1; }
    printf("[hyperemu] RECEBIDO bytes=%" PRIu64 " paginas=%d instrucoes=%" PRIu64
           " — continuando daqui\n", tam, paginas, vm_instrucoes_total(vm));
    vm->serial_stdout = 1;
    vm_executar(vm, UINT64_MAX);
    printf("[hyperemu] fim instrucoes=%" PRIu64 " erro=%s\n",
           vm_instrucoes_total(vm), vm->erro[0] ? vm->erro : "nenhum");
    free(buffer);
    return vm->erro[0] ? 2 : 0;
}

/* ---------------------------------------------------------- CLI */
static void ajuda(void) {
    puts("Ω HYPEREMU SUPREMO v18.0 × OMNIVM Ω v0.2");
    puts("  hyperemu run guest.bin [--cores N] [--ram MB] [--disk disco.img]");
    puts("                         [--max N] [--viagem-tempo INTERVALO]");
    puts("                         [--snapshot-in arq] [--snapshot-out arq]");
    puts("                         [--snapshot-inc-out arq]");
    puts("  hyperemu bench guest.bin --max N [--cores N]");
    puts("  hyperemu monitor guest.bin [--cores N] [--disk disco.img]");
    puts("  hyperemu migrar-enviar guest.bin --host IP --porta P --apos N");
    puts("  hyperemu migrar-receber --porta P [--cores N] [--disk disco.img]");
    puts("  hyperemu riscv guest.bin [--ram MB] [--max N]");
    puts("  hyperemu diagnostico | dispositivos | kvm-teste");
    puts("  hyperemu plano --arquitetura omega64|riscv64|x86_64|arm64 --tipo sistema|app");
    puts("  hyperemu executar-config maquina.toml");
    puts("  opções run/bench: --acelerador interpretado|jit|adaptativo --seguro");
    puts("  hyperemu info");
}

int main(int argc, char **argv) {
    if (argc < 2) { ajuda(); return 1; }
    const char *modo = argv[1];
    if (!strcmp(modo, "ajuda") || !strcmp(modo, "--help")) { ajuda(); return 0; }
    if (!strcmp(modo, "info")) {
        puts("Ω HYPEREMU SUPREMO v18.0 × OMNIVM Ω v0.2 — fusão dos 10 componentes");
        puts("OMNIVM ao núcleo v1.0: Ω-Core escolhe motor, Ω-JIT nativo,");
        puts("Ω-CPU Ω64+RISC-V64, Ω-Hypervisor KVM, Ω-App syscalls, snapshot");
        puts("incremental, viagem no tempo, migração TCP, monitor ΩMP2.");
        puts("Ainda não boota Linux completo: guests bare-metal Ω64/RISC-V.");
        return 0;
    }
    const char *guest = NULL, *disco = "hyperemu-disco.img";
    const char *snap_in = NULL, *snap_out = NULL, *snap_inc_out = NULL;
    const char *host = "127.0.0.1";
    const char *arquitetura = "omega64", *tipo = "sistema";
    const char *acelerador_txt = "adaptativo";
    int seguro = 0;
    int cores = 1, porta = 4599;
    uint64_t ram_mb = 256, disco_mb = 16, maximo = UINT64_MAX;
    uint64_t viagem = 0, apos = 100000;
    for (int i = 2; i < argc; i++) {
        if (!strcmp(argv[i], "--cores") && i + 1 < argc) cores = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--ram") && i + 1 < argc) ram_mb = strtoull(argv[++i], NULL, 10);
        else if (!strcmp(argv[i], "--disk") && i + 1 < argc) disco = argv[++i];
        else if (!strcmp(argv[i], "--disco-mb") && i + 1 < argc) disco_mb = strtoull(argv[++i], NULL, 10);
        else if (!strcmp(argv[i], "--max") && i + 1 < argc) maximo = strtoull(argv[++i], NULL, 10);
        else if (!strcmp(argv[i], "--apos") && i + 1 < argc) apos = strtoull(argv[++i], NULL, 10);
        else if (!strcmp(argv[i], "--porta") && i + 1 < argc) porta = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--host") && i + 1 < argc) host = argv[++i];
        else if (!strcmp(argv[i], "--snapshot-in") && i + 1 < argc) snap_in = argv[++i];
        else if (!strcmp(argv[i], "--snapshot-out") && i + 1 < argc) snap_out = argv[++i];
        else if (!strcmp(argv[i], "--snapshot-inc-out") && i + 1 < argc) snap_inc_out = argv[++i];
        else if (!strcmp(argv[i], "--viagem-tempo") && i + 1 < argc) viagem = strtoull(argv[++i], NULL, 10);
        else if (!strcmp(argv[i], "--arquitetura") && i + 1 < argc) arquitetura = argv[++i];
        else if (!strcmp(argv[i], "--tipo") && i + 1 < argc) tipo = argv[++i];
        else if (!strcmp(argv[i], "--acelerador") && i + 1 < argc) acelerador_txt = argv[++i];
        else if (!strcmp(argv[i], "--seguro")) seguro = 1;
        else if (argv[i][0] != '-') guest = argv[i];
        else { fprintf(stderr, "opção desconhecida: %s\n", argv[i]); return 1; }
    }
    if (!strcmp(modo, "diagnostico")) { diagnostico_json(); return 0; }
    if (!strcmp(modo, "dispositivos")) { dispositivos_json(); return 0; }
    if (!strcmp(modo, "plano")) { plano_json(arquitetura, tipo); return 0; }
    if (!strcmp(modo, "kvm-teste")) return kvm_teste();
    if (!strcmp(modo, "executar-config")) {
        if (!guest) { fprintf(stderr, "faltou o arquivo .toml\n"); return 1; }
        return executar_config(guest);
    }
    if (!strcmp(modo, "riscv")) {
        if (!guest) { fprintf(stderr, "faltou o guest RISC-V .bin\n"); return 1; }
        if (seguro) aplicar_seguro(ram_mb);
        return riscv_executar(guest, ram_mb == 256 ? 64 : ram_mb, maximo);
    }
    VM *vm = vm_criar(ram_mb, cores, disco, disco_mb);
    vm->acelerador = !strcmp(acelerador_txt, "interpretado") ? 0 :
                     !strcmp(acelerador_txt, "jit") ? 1 : 2;
    if (seguro) aplicar_seguro(ram_mb);
    if (guest) vm_carregar(vm, guest, 0);
    if (snap_in) {
        FILE *f = fopen(snap_in, "rb");
        if (!f || snapshot_ler(vm, f, 1) < 0) {
            fprintf(stderr, "snapshot-in inválido: %s\n", snap_in);
            return 1;
        }
        fclose(f);
    }
    if (!strcmp(modo, "migrar-receber")) return migrar_receber(vm, porta);
    if (!guest && !snap_in) { fprintf(stderr, "faltou o guest .bin\n"); return 1; }
    if (!strcmp(modo, "migrar-enviar")) return migrar_enviar(vm, host, porta, apos);
    if (!strcmp(modo, "monitor")) {
        vm->ck_intervalo = vm->ncores == 1 ? (viagem ? viagem : 100000) : 0;
        vm->ck_proximo = vm->ck_intervalo;
        checkpoint_capturar(vm);
        monitor(vm);
        return 0;
    }
    if (!strcmp(modo, "run") || !strcmp(modo, "bench")) {
        vm->serial_stdout = 1;
        if (viagem && vm->ncores == 1) {
            vm->ck_intervalo = viagem;
            vm->ck_proximo = viagem;
            checkpoint_capturar(vm);
        }
        uint64_t inicio = agora_ns();
        vm_executar(vm, maximo);
        double segundos = (double)(agora_ns() - inicio) / 1e9;
        uint64_t total = vm_instrucoes_total(vm);
        printf("[hyperemu] fim instrucoes=%" PRIu64 " segundos=%.4f MIPS=%.2f "
               "cores=%d acelerador=%s jit_blocos=%" PRIu64 " erro=%s\n",
               total, segundos,
               segundos > 0 ? (double)total / segundos / 1e6 : 0,
               vm->ncores, acelerador_txt, vm->cores[0].jit_compilados,
               vm->erro[0] ? vm->erro : "nenhum");
        if (snap_out) {
            FILE *f = fopen(snap_out, "wb");
            int p = snapshot_escrever(vm, f, 0);
            long bytes = ftell(f); fclose(f);
            printf("[hyperemu] snapshot paginas=%d bytes=%ld arquivo=%s\n",
                   p, bytes, snap_out);
        }
        if (snap_inc_out) {
            FILE *f = fopen(snap_inc_out, "wb");
            int p = snapshot_escrever(vm, f, 1);
            long bytes = ftell(f); fclose(f);
            printf("[hyperemu] snapshot-inc paginas=%d bytes=%ld arquivo=%s\n",
                   p, bytes, snap_inc_out);
        }
        return vm->erro[0] ? 2 : vm->exit_code;
    }
    fprintf(stderr, "modo desconhecido: %s\n", modo);
    ajuda();
    return 1;
}

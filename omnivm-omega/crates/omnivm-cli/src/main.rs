//! Ω-CONTROL em Rust: gerencia pelo Ω-CORE e executa pelo núcleo
//! HYPEREMU em C. Nenhum motor é declarado sem implementação real.

use omnivm_backends::todos;
use omnivm_core::{
    select_mode, EngineCapabilities, HostCapabilities, SecurityPolicy, VmConfig,
    VmManager, VmState,
};
use std::env;
use std::path::PathBuf;
use std::process::{exit, Command};

fn hyperemu_bin() -> Option<PathBuf> {
    if let Ok(caminho) = env::var("HYPEREMU_BIN") {
        let p = PathBuf::from(caminho);
        if p.exists() {
            return Some(p);
        }
    }
    let mut candidatos = vec![PathBuf::from("./hyperemu"), PathBuf::from("../hyperemu")];
    if let Ok(exe) = env::current_exe() {
        if let Some(dir) = exe.parent() {
            candidatos.push(dir.join("hyperemu"));
            candidatos.push(dir.join("../../hyperemu"));
            candidatos.push(dir.join("../../../hyperemu"));
        }
    }
    candidatos.into_iter().find(|p| p.exists())
}

fn argumento(args: &[String], nome: &str) -> Option<String> {
    args.windows(2)
        .find(|par| par[0] == nome)
        .map(|par| par[1].clone())
}

fn diagnostico() -> i32 {
    let host = HostCapabilities::detect();
    let bin = hyperemu_bin();
    let engines = EngineCapabilities::detect(&host, bin.is_some());
    println!("OMNIVM Ω ENGINE 0.2 × HYPEREMU");
    println!("hospedeiro: {}", host.resumo_json());
    println!(
        "motores: hipervisor={} jit={} emulacao={} hyperemu={}",
        engines.native_virtualization,
        engines.dynamic_translation,
        engines.full_emulation,
        bin.as_ref()
            .map(|p| p.display().to_string())
            .unwrap_or_else(|| "não encontrado (rode make)".into())
    );
    for backend in todos(&host) {
        println!(
            "backend {}: {} — {}",
            backend.nome,
            if backend.disponivel {
                "disponível"
            } else {
                "indisponível"
            },
            backend.motivo
        );
    }
    0
}

fn plano(args: &[String]) -> i32 {
    let arquitetura = argumento(args, "--arquitetura").unwrap_or_else(|| "omega64".into());
    let host = HostCapabilities::detect();
    let engines = EngineCapabilities::detect(&host, hyperemu_bin().is_some());
    match select_mode(&host, &arquitetura, &engines) {
        Ok(modo) => {
            println!(
                "{{\"arquitetura\":\"{}\",\"motor\":\"{}\",\"estado\":\"pronto\"}}",
                arquitetura,
                modo.nome()
            );
            0
        }
        Err(erro) => {
            println!(
                "{{\"arquitetura\":\"{}\",\"estado\":\"bloqueado\",\"motivo\":\"{}\"}}",
                arquitetura, erro
            );
            3
        }
    }
}

fn executar(args: &[String]) -> i32 {
    let guest = match argumento(args, "--guest") {
        Some(g) => g,
        None => {
            eprintln!("uso: omnivm executar --guest <arquivo.bin> [--arquitetura omega64|riscv64] [--cores N] [--ram MB] [--seguro]");
            return 1;
        }
    };
    let arquitetura = argumento(args, "--arquitetura").unwrap_or_else(|| "omega64".into());
    let cores: u32 = argumento(args, "--cores")
        .and_then(|v| v.parse().ok())
        .unwrap_or(1);
    let ram: u64 = argumento(args, "--ram")
        .and_then(|v| v.parse().ok())
        .unwrap_or(256);
    let seguro = args.iter().any(|a| a == "--seguro");

    let host = HostCapabilities::detect();
    let bin = match hyperemu_bin() {
        Some(b) => b,
        None => {
            eprintln!("núcleo HYPEREMU não encontrado: rode make na raiz do projeto ou defina HYPEREMU_BIN");
            return 1;
        }
    };
    let mut config = VmConfig::new("omnivm-execucao", &arquitetura, cores, ram);
    config.guest = Some(guest.clone());
    config.secure = seguro;

    let policy = SecurityPolicy::para_hospedeiro(&host);
    if let Err(erro) = policy.autorizar(&config) {
        eprintln!("Ω-SECURITY bloqueou: {erro}");
        return 1;
    }
    let engines = EngineCapabilities::detect(&host, true);
    let modo = match select_mode(&host, &arquitetura, &engines) {
        Ok(m) => m,
        Err(erro) => {
            eprintln!("{erro}");
            return 3;
        }
    };
    println!("[omnivm] motor escolhido: {}", modo.nome());

    let mut manager = VmManager::new();
    let id = match manager.create(config) {
        Ok(id) => id,
        Err(erro) => {
            eprintln!("{erro}");
            return 1;
        }
    };
    let _ = manager.set_state(id, VmState::Starting);
    let _ = manager.set_state(id, VmState::Running);

    let mut comando = Command::new(&bin);
    if arquitetura == "riscv64" {
        comando.arg("riscv").arg(&guest);
    } else {
        comando
            .arg("run")
            .arg(&guest)
            .arg("--cores")
            .arg(cores.to_string())
            .arg("--ram")
            .arg(ram.to_string());
        if seguro {
            comando.arg("--seguro");
        }
    }
    let status = comando.status();
    match status {
        Ok(status) => {
            let codigo = status.code().unwrap_or(1);
            let _ = manager.finish(id, codigo);
            println!(
                "[omnivm] vm {} estado={} saida={}",
                id,
                manager.get(id).map(|v| v.state.nome()).unwrap_or("?"),
                codigo
            );
            codigo
        }
        Err(erro) => {
            let _ = manager.set_state(id, VmState::Failed);
            eprintln!("falha ao executar o HYPEREMU: {erro}");
            1
        }
    }
}

fn kvm_teste() -> i32 {
    let host = HostCapabilities::detect();
    for backend in todos(&host) {
        if backend.nome == "Linux/KVM" && !backend.disponivel {
            println!(
                "{{\"motor\":\"Ω-Hypervisor\",\"estado\":\"bloqueado\",\"motivo\":\"{}\"}}",
                backend.motivo
            );
            return 3;
        }
    }
    match hyperemu_bin() {
        Some(bin) => Command::new(bin)
            .arg("kvm-teste")
            .status()
            .map(|s| s.code().unwrap_or(1))
            .unwrap_or(1),
        None => {
            eprintln!("núcleo HYPEREMU não encontrado");
            1
        }
    }
}

fn demo() -> i32 {
    let codigo = diagnostico();
    let host = HostCapabilities::detect();
    let engines = EngineCapabilities::detect(&host, hyperemu_bin().is_some());
    let mut manager = VmManager::new();
    let config = VmConfig::new("OMEGA-TEST", "omega64", 1, 512);
    match manager.create(config.clone()) {
        Ok(id) => {
            println!("VM criada: {id}");
            match select_mode(&host, &config.architecture, &engines) {
                Ok(modo) => println!("Modo: {}", modo.nome()),
                Err(erro) => println!("Execução: {erro}"),
            }
        }
        Err(erro) => println!("Erro: {erro}"),
    }
    println!("VMs cadastradas: {}", manager.count());
    codigo
}

fn main() {
    let args: Vec<String> = env::args().collect();
    let codigo = match args.get(1).map(|s| s.as_str()) {
        Some("diagnostico") => diagnostico(),
        Some("plano") => plano(&args),
        Some("executar") => executar(&args),
        Some("kvm-teste") => kvm_teste(),
        Some("ajuda") | Some("--help") | Some("-h") => {
            println!("omnivm diagnostico | plano --arquitetura X | executar --guest G [--arquitetura omega64|riscv64] [--cores N] [--ram MB] [--seguro] | kvm-teste");
            0
        }
        _ => demo(),
    };
    exit(codigo);
}

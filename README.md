# DeskLink 🖥️📱

**Transforme seu tablet Android em um segundo monitor de alta velocidade para Windows 11 via cabo USB.**

O **DeskLink** é uma solução de código aberto focada em produtividade e baixíssima latência, permitindo estender ou espelhar a área de trabalho do Windows diretamente em um dispositivo Android sem depender de conexões Wi-Fi instáveis.

---

## ✨ Principais Recursos

* **Conexão Direta via USB:** Transmissão de dados estável e imune a interferências de rede sem fio, mantendo o dispositivo carregado durante o uso.
* **Baixíssima Latência (60 FPS):** Captura e decodificação aceleradas por hardware (GPU) para resposta imediata do cursor e fluidez na reprodução.
* **Modo Estendido e Espelhado:** Integração nativa com as configurações de exibição do Windows 11.
* **Suporte a Toque (Touchscreen):** Controle janelas e aplicativos do PC diretamente pela tela do tablet.

---

## 🏗️ Arquitetura do Sistema

O projeto é dividido em dois módulos principais que se comunicam através de uma ponte TCP sobre USB:

1. **DeskLink Server (Windows Host):**
   * **Driver Virtual:** Implementação de um *Indirect Display Driver (IDD)* via UMDF para criar um monitor virtual reconhecido nativamente pelo Windows.
   * **Captura de Tela:** Uso da *DXGI Desktop Duplication API* para capturar os quadros diretamente da memória de vídeo.
   * **Encoding:** Compressão de vídeo H.264/H.265 em tempo real utilizando aceleração de hardware (NVENC, QuickSync ou AMF).

2. **DeskLink Client (Android App):**
   * **Comunicação:** Conexão via socket TCP (utilizando *ADB Port Forwarding* em desenvolvimento ou protocolo *Android Open Accessory - AOA* em produção).
   * **Decoding:** Decodificação nativa via hardware utilizando a API `MediaCodec` do Android.
   * **Renderização:** Exibição direta em `SurfaceView` em tela cheia para eliminar sobrecarga de interface.

---

## 📂 Estrutura do Repositório

```text
DeskLink/
├── windows-server/          # Código-fonte do DeskLink Server (C++ / DirectX / IDD)
│   ├── driver/              # Arquivos do Indirect Display Driver
│   └── host-app/            # Aplicação de captura, encoding e servidor TCP
├── android-client/          # Projeto Android Studio (Kotlin / MediaCodec)
│   └── app/src/main/        # Código-fonte do aplicativo cliente
├── docs/                    # Diagramas de arquitetura e guias técnicos
└── README.md
```

---

## 🚀 Como Executar (Ambiente de Desenvolvimento / MVP)

### Pré-requisitos
* **PC:** Windows 10 (1903+) ou Windows 11, Visual Studio 2022 (com suporte a C++ e Windows SDK), Android Platform Tools (ADB).
* **Tablet:** Android 8.0 (API 26) ou superior com a opção **Depuração USB** ativada nas Opções do Desenvolvedor.
* **Hardware:** Cabo USB com suporte à transferência de dados.

### 1. Configurando a Ponte USB (ADB)
Conecte o tablet ao computador via cabo USB e execute o comando abaixo no terminal do PC para redirecionar a porta de comunicação:

```bash
adb forward tcp:8080 tcp:8080
```

### 2. Iniciando o DeskLink Server (Windows)
1. Abra a solução localizada em `windows-server/` no Visual Studio.
2. Compile o projeto em modo `Release` (x64).
3. Execute o binário `DeskLinkServer.exe`. O servidor iniciará a captura e aguardará a conexão na porta `8080`.

### 3. Iniciando o DeskLink Client (Android)
1. Abra a pasta `android-client/` no Android Studio.
2. Selecione o seu tablet conectado e clique em **Run** (`Shift + F10`).
3. O aplicativo se conectará automaticamente a `localhost:8080` e começará a exibir a tela do computador.

---

## 🗺️ Roadmap do Projeto

- [x] Definição da arquitetura e estrutura base
- [ ] **MVP:** Captura da tela principal via DXGI + streaming H.264 via ADB
- [ ] Implementação do *Indirect Display Driver (IDD)* para modo de tela estendida real
- [ ] Suporte a envio de eventos de toque (Touch Input) do Android para o Windows
- [ ] Migração da comunicação USB para o protocolo *Android Open Accessory (AOA)* (dispensando o ADB)
- [ ] Interface gráfica (GUI) no Windows para ajuste de resolução, taxa de quadros (FPS) e bitrate

---

## 🤝 Contribuição

Contribuições são bem-vindas! Se você tem experiência com C++, DirectX, drivers UMDF do Windows ou `MediaCodec` no Android:

1. Faça um *Fork* do projeto.
2. Crie uma *Branch* para sua funcionalidade (`git checkout -b feature/nova-funcionalidade`).
3. Faça o *Commit* das suas alterações (`git commit -m 'Adiciona nova funcionalidade'`).
4. Faça o *Push* para a *Branch* (`git push origin feature/nova-funcionalidade`).
5. Abra um *Pull Request*.

---

## 📄 Licença

Este projeto está sob a licença MIT. Veja o arquivo [LICENSE](LICENSE) para mais detalhes.

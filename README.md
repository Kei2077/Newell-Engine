# Newell Engine 🍵

Motor gráfico 3D em C++ usando Vulkan com vitrificação moderna, SDL3 e vk-bootstrap.

## 📋 Visão Geral

O Newell Engine é um motor gráfico em desenvolvimento que demonstra o uso de APIs gráficas modernas para renderização 3D. Esta versão ("Marco 1") implementa uma pipeline de renderização Vulkan completa, incluindo:

- Instância Vulkan com validação
- Seleção de dispositivo físico
- Dispositivo lógico e filas de comandos
- Swapchain com suporte a Vulkan 1.3
- Renderização dinâmica (Dynamic Rendering)
- Sincronização moderna via semáforos e fences
- Múltiplas trilhas (In-Flight) para renderização assíncrona
- Sistema de entrada via SDL3

## 🎯 Características Principais

### Tecnologia Gráfica
- **Vulkan 1.4** com recursos da família Vulkan 1.3
- **Dynamic Rendering** - Pipeline moderna que elimina necessidade de render passos
- **Synchronization2** - Sistema de sincronização de nível 2
- **vk-bootstrap** - Wrapper para configuração simples do Vulkan
- **SDL3** - Sistema de janela e entrada

### Recursos Implementados
✅ Instância Vulkan customizada com motor de depuração  
✅ Seleção de GPU prioritária  
✅ Swapchain configurável com formatos de cor  
✅ Renderização de triângulo com cores RGB distintas  
✅ Sincronização multi-quadro (2 frames em voar)  
✅ Gerenciamento de memória e barreiras de transição  
✅ Construção automática de shaders SPIR-V via CMake  

## 🏗️ Estrutura do Projeto

```
Engine/
├── src/
│   └── main.cpp              # Código principal do motor
├── shaders/
│   ├── triangle.vert         # Shader de vértice (GLSL)
│   └── triangle.frag         # Shader de fragmento (GLSL)
├── CMakeLists.txt            # Configuração do CMake
├── README.md                 # Este arquivo
└── build/                    # Build gerenciado (não rastreado)
```

## 📦 Dependências

### Pré-requisitos de Sistema

- **Compilador C++** (C++20 mínimo)
  ```bash
  gcc >= 13.0  # Ubuntu/Debian
  clang >= 16.0  # macOS/Linux
  ```

- **Vulkan SDK** (vulkan-tools recomendado para validação)
  ```bash
  # Ubuntu/Debian
  sudo apt install vulkan-tools libvulkan-dev

  # Arch Linux
  sudo pacman -S vulkan-tools vulkan-headers

  # macOS (via Homebrew)
  brew install vulkan-headers vulkan-loader
  ```

- **GLSL Compiler** (glslc)
  ```bash
  # Ubuntu/Debian
  sudo apt install mesa-common-dev

  # macOS (via Homebrew)
  brew install glslc
  ```

### Dependências via CMake (FetchContent)

1. **SDL3** (commit: release-3.2.6)
   - Biblioteca de juntas e entrada de usuário
   - Gerenciamento automático via FetchContent

2. **vk-bootstrap** (branch: main)
   - Wrapper convenience para vulkan-hpp
   - Facilita criação de instância, seleção de dispositivos e swapchains

## 🚀 Configuração e Compilação

### Passo 1: Clonar dependências (apenas uma vez)
```bash
git clone <repository-url> Engine
cd Engine
```

### Passo 2: Configurar e compilar
Os arquivos de shader serão compilados automaticamente durante o build.

```bash
mkdir build && cd build
cmake ..
cmake --build .
```

### Opções de Compilação Opcionais

Para bibliotecas de depuração:
```bash
cmake -DCMAKE_BUILD_TYPE=Debug ..
```

Para sanitizadores de memória (ativados por padrão):
```bash
cmake -DCMAKE_BUILD_TYPE=Debug ..
# Detecta vazamentos de memória, uso de memória inválida, etc.
```

## ▶️ Execução

```bash
cd build
./engine
```

### Controles:
- **ESC** - Encerrar o motor
- **Fechar janela** - Encerrar o motor

### Observação de Rede
O motor foi testado com sucesso em **Linux**. Em Windows e macOS, pode ser necessário ajustes na configuração de janela Vulkan via SDL3.

## 🔧 Configuração Técnica

### Vulkan Instance
```cpp
InstanceBuilder
    .set_app_name("Newell Engine")
    .set_engine_name("Engine")
    .request_validation_layers(true)
    .require_api_version(VK_API_VERSION_1_4)
    .use_default_debug_messenger()
```

### Swapchain
- Formato: B8G8R8A8_UNORM (SRGB)
- Modo de apresentação: FIFO_KHR
- Resolução: 800x600
- PDX: 2 frames em voar

### Pipeline de Renderização
- **Shader Stages**: Vertex + Fragment
- **Topologia**: Triángulos (VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST)
- **Polygon Mode**: Preenchimento (GL_FILL)
- **Dynamic States**: Viewport e Scissor
- **Renderização**: Dynamic Rendering (VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO)

### Sincronização
- Semáforos por quadro (imageAvailable, renderFinished)
- Fences por quadro para coordenação
- Estados de transição: Undefined → Attachment Optimal → Present Source

## 📊 Fluxo de Execução

1. **Inicialização SDL3**
   - Criação da janela com suporte Vulkan
   - Configuração do surface Vulkan

2. **Criação de Instância Vulkan**
   - Configuração do contexto de aplicação
   - Inicialização do errorHandler/messenger

3. **Seleção de Dispositivo**
   - Verificação de requisitos Vulkan 1.3
   - Keywords: Dynamic Rendering, Synchronization2
   - Prioridade para GPUs com suporte a vulkan-hpp

4. **Criação de Swapchain**
   - Compatibilidade com surface
   - Seleção de formato e modo de apresentação

5. **Construção do Pipeline Gráfico**
   - Shaders compilados automaticamente
   - Configuração de todos os estados estáticos
   - Configuração de dynamic states

6. **Loop de Renderização**
   - Waiting for fences (garantir que frame anterior terminou)
   - Acquire swapchain image (e verificar erosão)
   - Recreate command buffers (reset)
   - Entering recording command buffer
   - Transição de layout (Upload → Attachment Optimal)
   - Dynamic rendering begin/render/end
   - Bind pipeline + draw
   - Transition de layout (Attachment Optimal → Present)
   - Submit queue com semáforos
   - Present swapchain image

7. **Limpeza**
   - Esperar todos os trabalhos da fila
   - Destruir comandos, semáforos, fences
   - Destruir pipeline e recursos
   - Limpar vk-bootstrap resources
   - Destruir janela SDL3

## 💡 Destaques e Melhorias

### Inovações em Marco 1:
✅ **Dynamic Rendering** - Elimina necessidade de render pass  
✅ **Synchronization2** - Pipeline STage 2 moderna  
✅ **Automático shaders SPV** - glslc via CMake  
✅ **Minimazing false leaks** - Configuração LSan  
✅ **Validação clara** - Mensagens de erro detalhadas  

## 📝 Notas de Desenvolvimento

### Compatibilidade Vulkan-HPP
O projeto utiliza `vulkan-hpp` (via vk-bootstrap) com as seguintes features:
```cpp
VkPhysicalDeviceVulkan13Features structures{
    .dynamicRendering = VK_TRUE,
    .synchronization2 = VK_TRUE
};
```

### Interface SDL3
Nota sobre a API do SDL3 em relação ao SDL2:
- `SDL_Init` retorna `bool` (não `int`)
- `SDL_CreateWindow` possui assinatura diferente para Vulkan
- Eventos mapeados explicitamente para "years of the event system"

### Validação de ERROS
A engine possui um sistema robusto de verificação de resultado Vulkan:
```cpp
void checkVkResult(VkResult result, const char* where) {
    if (result != VK_SUCCESS) {
        std::cerr << "Vulkan error in " << where << ": " << result << std::endl;
        std::abort();
    }
}
```

## 🔬 Testes e Depuração

### Verificar Suporte Vulkan
```bash
vulkaninfo | grep -E "Version|driverName|driverInfo"
```

### Validação de Shaders
```bash
glslc shaders/triangle.vert -o build/shaders/triangle.spv
glslc shaders/triangle.frag -o build/shaders/triangle.spv
```

### Utilitários de Validação (necessário Vulkan SDK completa)
- `vulkanvalidateresources` - Lista recursos disponíveis
- `glslValidator` (múltiplos comandos para formatos diferentes)

## 🛠️ Desenvolvimento Futuro

Próximas etapas planejadas:
- Camera system com controle de zoom
- Materiais PBR
- Sistema de objetos/modelos 3D
- Sistemas de partículas
- Sistema de física básico
- Camera cinematica
- Netloading e sync (vulkan-khr-rsync)

## 📚 Referências

- [Vulkan Specification](https://www.khronos.org/registry/vulkan/)
- [vk-bootstrap GitHub](https://github.com/charles-lunarg/vk-bootstrap)
- [SD3 Documentation](https://wiki.libsdl.org/SDL3/CategoryAPI)
- [Vulkan-HPP Bindings](https://github.com/KhronosGroup/Vulkan-HPP)

## 📄 Licença

Este projeto é uma demonstração educacional. Consulte a licença do Vulkan SDK, vk-bootstrap (MIT), e SDL3 (zlib/libpng) para detalhes.

---

**Status**: 🟢 Em desenvolvimento (Marco 1 completo)  
**Platform**: Linux (testado)  
**Validação**: ✅ Validação habilitada com mensagens detalhadas
# Controle Pedal Odontológico - Firmware do Cliente BLE (ESP32)

Este repositório contém o firmware para o pedal odontológico baseado em ESP32, atuando como um cliente BLE que se conecta a um servidor (atuador/válvula) para envio de comandos.

## Funcionalidades
- **Conexão BLE Automática:** Busca e conecta automaticamente ao servidor com UUID específico.
- **Dois Modos de Operação:**
  - **Progressivo:** Envia valores proporcionais (0-100%) conforme a pressão no pedal.
  - **Chave (On/Off):** Envia comando de Ligar/Desligar ao ultrapassar 50% do curso.
- **Troca de Modo Simplificada:** Pressione o pedal até o fundo e solte 3 vezes rapidamente (dentro de 2 segundos) para alternar entre os modos.
- **Feedback Visual (LED):**
  - **Aceso Fixo:** Modo Progressivo (Conectado).
  - **Piscando Lento:** Modo Chave (Conectado).
  - **Piscando Rápido (Strobe):** Bateria Fraca (< 3.3V).
  - **Apagado:** Desconectado ou em Deep Sleep.
- **Economia de Energia (Deep Sleep):** Entra em modo de suspensão após 30 minutos de inatividade. Acorda automaticamente ao pressionar o pedal.
- **Persistência:** O último modo de operação selecionado é salvo na memória e restaurado ao ligar.

## Hardware e Conexões

### Pinagem (ESP32)
| Componente | Pino ESP32 | Observação |
| :--- | :--- | :--- |
| **Sensor Pedal** (Potenciômetro/Hall) | GPIO 34 (ADC1_CH6) | Entrada Analógica |
| **Monitor Bateria** (Divisor Tensão) | GPIO 35 (ADC1_CH7) | Entrada Analógica |
| **LED Status** | GPIO 2 | Saída Digital (Built-in LED) |

### Esquema de Ligação do Monitor de Bateria
Para monitorar a tensão da bateria (Li-Ion 3.7V - 4.2V), é necessário um **Divisor de Tensão Resistivo** para reduzir a tensão pela metade, garantindo que não ultrapasse o limite de 3.3V do pino do ESP32.

**Componentes Necessários:**
- 2x Resistores de **100kΩ** (ou qualquer par de valor igual entre 10kΩ e 100kΩ).

**Ligação:**
```text
Bateria (+) ────[ R1 (100kΩ) ]────┬──── GPIO 35 (ESP32)
                                  │
                                [ R2 (100kΩ) ]
                                  │
Bateria (-) ──────────────────────┴──── GND (ESP32)
```

**Cálculo:**
- `Vout = Vin * (R2 / (R1 + R2))`
- Com R1 = R2 = 100kΩ -> `Vout = Vin * 0.5` (Metade da tensão da bateria).
- O firmware lê o valor analógico, converte e multiplica por 2 para obter a tensão real.

## Como Usar
1. **Compilar e Upload:** Utilize o PlatformIO para compilar e gravar o firmware no ESP32.
2. **Operação:** Ao ligar, o LED piscará procurando conexão. Quando conectar, o LED indicará o modo atual.
3. **Trocar Modo:** Dê 3 pisadas rápidas no pedal para alternar entre Progressivo e On/Off.

## Requisitos
- PlatformIO
- ESP32 Dev Module

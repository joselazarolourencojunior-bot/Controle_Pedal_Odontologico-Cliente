#include <Arduino.h>
#include <BLEDevice.h>
#include <BLEUtils.h>
#include <BLEScan.h>
#include <BLEAdvertisedDevice.h>
#include <Preferences.h>

// --- Configurações do Hardware ---
#define PIN_ADC 34          // Pino do Potenciômetro/Sensor Hall
#define PIN_LED 2           // LED Built-in para status (opcional)
#define PIN_BATTERY 35      // Pino ADC para leitura da bateria (Assumindo divisor 1:1)

// --- Configurações da Bateria ---
#define BAT_MIN_VOLTAGE 3300 // 3.3V (mV) - Limite para considerar fraca
#define BAT_MAX_VOLTAGE 4200 // 4.2V (mV) - Carga completa
#define BAT_READ_INTERVAL 10000 // Ler a cada 10 segundos
// Fator de correção do ADC e Divisor de Tensão
// ESP32 ADC lê até ~3.3V no máximo (com atenuação 11dB). 
// Divisor 1:1 (R1=R2) divide a tensão por 2.
// Então leitura ADC * (3.3 / 4095) * 2 = Tensão em Volts.
// Fator = (3300 / 4095.0) * 2.0;

// --- Configurações do BLE ---
// UUIDs do Servidor (Válvula/Motor)
static BLEUUID serviceUUID("4fafc201-1fb5-459e-8fcc-c5c9c331914b");
static BLEUUID charUUID("beb5483e-36e1-4688-b7f5-ea07361b26a8");

// --- Variáveis de Controle ---
boolean doConnect = false;
boolean connected = false;
boolean doScan = false;
BLEClient* pClient = nullptr;
BLERemoteCharacteristic* pRemoteCharacteristic;
BLEAdvertisedDevice* myDevice = nullptr;

// --- Calibração e Histerese ---
const int ADC_MIN = 0;      // Ajustar conforme leitura mínima real
const int ADC_MAX = 4095;   // Ajustar conforme leitura máxima real
const int HISTERESE = 2;    // Margem de variação para evitar flood (em %)

int lastSentValue = -1;
unsigned long lastSendTime = 0;
const int SEND_INTERVAL = 50; // Intervalo mínimo entre envios (ms)

// --- Gerenciamento de Modo de Operação ---
// 0 = Progressivo (Motor de Passo), 1 = Chave (Relé)
int operatingMode = 0;
Preferences preferences;

// --- Detecção de "3 Pisadas Rápidas" ---
int pedalStrokes = 0;
unsigned long lastStrokeTime = 0;
bool isPedalPressed = false;
const int STROKE_TIMEOUT = 2000; // Tempo máximo para completar as 3 pisadas (ms)
const int PRESS_THRESHOLD = 90;  // % para considerar pressionado
const int RELEASE_THRESHOLD = 10; // % para considerar solto

// --- Gerenciamento de Energia (Deep Sleep) ---
// 30 minutos em milissegundos
#define INACTIVITY_TIMEOUT_MS (30UL * 60UL * 1000UL) 
unsigned long lastActivityTime = 0;

// --- Monitoramento de Bateria ---
bool isLowBattery = false;
unsigned long lastBatteryReadTime = 0;

// --- Protótipos ---
void updateLedStatus();
void toggleOperatingMode();
void checkModeSwitch(int percentValue);
void enterDeepSleep();
void checkBatteryLevel();

// --- Callback do Cliente ---
class MyClientCallback : public BLEClientCallbacks {
  void onConnect(BLEClient* pclient) {
    connected = true;
    Serial.println("Conectado ao Servidor BLE!");
    updateLedStatus();
  }

  void onDisconnect(BLEClient* pclient) {
    connected = false;
    Serial.println("Desconectado!");
    digitalWrite(PIN_LED, LOW); // Desliga LED ao desconectar
    // Ao desconectar, sinaliza para voltar a escanear/reconectar
    doScan = true;
  }
};

// --- Callback do Scanner ---
class MyAdvertisedDeviceCallbacks: public BLEAdvertisedDeviceCallbacks {
  void onResult(BLEAdvertisedDevice advertisedDevice) {
    Serial.print("Dispositivo BLE Encontrado: ");
    Serial.println(advertisedDevice.toString().c_str());

    // Verifica se o dispositivo encontrado tem o Service UUID que procuramos
    if (advertisedDevice.haveServiceUUID() && advertisedDevice.is(serviceUUID)) {
      Serial.println("Servidor Alvo Encontrado!"); 
      BLEDevice::getScan()->stop();
      
      // Limpa dispositivo anterior se houver
      if (myDevice != nullptr) {
        delete myDevice;
        myDevice = nullptr;
      }
      
      myDevice = new BLEAdvertisedDevice(advertisedDevice);
      doConnect = true;
      doScan = true;
    }
  }
};

bool connectToServer() {
  Serial.print("Conectando a ");
  Serial.println(myDevice->getAddress().toString().c_str());

  // Conecta ao servidor remoto usando o cliente global
  if (!pClient->connect(myDevice)) {
    Serial.println(" - Falha ao conectar ao dispositivo.");
    return false;
  }
  Serial.println(" - Conectado ao servidor");

  // Obtém o serviço
  BLERemoteService* pRemoteService = pClient->getService(serviceUUID);
  if (pRemoteService == nullptr) {
    Serial.print(" - Falha ao encontrar o UUID do serviço: ");
    Serial.println(serviceUUID.toString().c_str());
    pClient->disconnect();
    return false;
  }
  Serial.println(" - Serviço encontrado");

  // Obtém a característica
  pRemoteCharacteristic = pRemoteService->getCharacteristic(charUUID);
  if (pRemoteCharacteristic == nullptr) {
    Serial.print(" - Falha ao encontrar o UUID da característica: ");
    Serial.println(charUUID.toString().c_str());
    pClient->disconnect();
    return false;
  }
  Serial.println(" - Característica encontrada");

  // Verifica se pode escrever
  if(pRemoteCharacteristic->canWrite()) {
    Serial.println(" - Característica suporta escrita. Pronto!");
  }

  connected = true;
  updateLedStatus(); // Atualiza LED ao conectar
  return true;
}

void updateLedStatus() {
  if (!connected) {
    digitalWrite(PIN_LED, LOW);
    return;
  }
  // A lógica principal de piscar está no loop() agora
}

void toggleOperatingMode() {
  operatingMode = !operatingMode; // Alterna 0 <-> 1
  
  // Salva na memória não volátil
  preferences.begin("pedal-config", false);
  preferences.putInt("mode", operatingMode);
  preferences.end();

  Serial.print("Modo Alterado para: ");
  Serial.println(operatingMode == 0 ? "Progressivo" : "Chave (On/Off)");

  // Feedback visual de troca: Pisca rápido 5 vezes
  for(int i=0; i<5; i++) {
    digitalWrite(PIN_LED, !digitalRead(PIN_LED));
    delay(100);
  }
  updateLedStatus();
  
  // Reseta timer de inatividade ao trocar de modo
  lastActivityTime = millis();
}

void checkModeSwitch(int percentValue) {
  unsigned long currentMillis = millis();

  // Se passou muito tempo desde a última pisada, reseta o contador
  if (pedalStrokes > 0 && (currentMillis - lastStrokeTime > STROKE_TIMEOUT)) {
    pedalStrokes = 0;
    Serial.println("Timeout de troca de modo. Resetando contador.");
  }

  // Detecta borda de subida (Pressionou)
  if (!isPedalPressed && percentValue > PRESS_THRESHOLD) {
    isPedalPressed = true;
  }
  
  // Detecta borda de descida (Soltou) - Conta como uma "pisada completa"
  if (isPedalPressed && percentValue < RELEASE_THRESHOLD) {
    isPedalPressed = false;
    pedalStrokes++;
    lastStrokeTime = currentMillis;
    Serial.print("Pisada detectada: ");
    Serial.println(pedalStrokes);

    if (pedalStrokes >= 3) {
      toggleOperatingMode();
      pedalStrokes = 0; // Reseta após trocar
    }
  }
}

void enterDeepSleep() {
  Serial.println("Inatividade detectada (30 min). Entrando em Deep Sleep...");
  Serial.flush(); 
  
  // Desliga LED
  digitalWrite(PIN_LED, LOW);
  
  // Configura wakeup externo
  // GPIO 34 (ADC) é RTC_GPIO.
  // ext0_wakeup acorda quando o pino está em um nível lógico específico (0 ou 1).
  // Assumindo que pedal em repouso = 0V (LOW). Então acordamos se for HIGH.
  // Nota: Isso requer que a "pisada" gere tensão suficiente para ser lida como HIGH lógico (> ~2.5V).
  esp_sleep_enable_ext0_wakeup(GPIO_NUM_34, 1); 

  // Inicia Deep Sleep
  esp_deep_sleep_start();
}

void checkBatteryLevel() {
  unsigned long currentMillis = millis();
  if (currentMillis - lastBatteryReadTime >= BAT_READ_INTERVAL) {
    lastBatteryReadTime = currentMillis;
    
    // Leitura do ADC da bateria
    int rawValue = analogRead(PIN_BATTERY);
    
    // Conversão para milivolts
    // Assumindo divisor de tensão 1:1 (R1=R2) -> Vbat = Vpin * 2
    // Vpin = (rawValue / 4095.0) * 3300mV
    // Vbat = (rawValue / 4095.0) * 3300 * 2
    float batteryVoltage = (rawValue / 4095.0) * 3300.0 * 2.0;
    
    // Verifica se está abaixo do mínimo
    if (batteryVoltage < BAT_MIN_VOLTAGE) {
      isLowBattery = true;
      Serial.print("Bateria Fraca! ");
    } else {
      isLowBattery = false;
      Serial.print("Bateria OK. ");
    }
    Serial.print("Voltagem: ");
    Serial.print(batteryVoltage);
    Serial.println(" mV");
  }
}

void setup() {
  Serial.begin(115200);
  
  // Imprime motivo do reset (para debug saber se acordou do sleep)
  if (esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_EXT0) {
    Serial.println("Acordou do Deep Sleep pelo Pedal!");
  }

  pinMode(PIN_ADC, INPUT);
  pinMode(PIN_BATTERY, INPUT); // Configura pino da bateria
  pinMode(PIN_LED, OUTPUT);
  
  // Recupera último modo salvo
  preferences.begin("pedal-config", true);
  operatingMode = preferences.getInt("mode", 0); // Padrão 0
  preferences.end();
  
  Serial.println("Iniciando Cliente BLE - Pedal Odontológico...");
  Serial.print("Modo Inicial: ");
  Serial.println(operatingMode == 0 ? "Progressivo" : "Chave (On/Off)");

  BLEDevice::init("Pedal_Cliente");

  // Cria o cliente uma única vez
  pClient = BLEDevice::createClient();
  pClient->setClientCallbacks(new MyClientCallback());

  // Configura o Scanner BLE
  BLEScan* pBLEScan = BLEDevice::getScan();
  pBLEScan->setAdvertisedDeviceCallbacks(new MyAdvertisedDeviceCallbacks());
  pBLEScan->setInterval(1349);
  pBLEScan->setWindow(449);
  pBLEScan->setActiveScan(true);
  pBLEScan->start(5, false); // Scan inicial
  
  lastActivityTime = millis(); // Inicializa timer de atividade
  
  // Leitura inicial da bateria
  checkBatteryLevel();
}

void loop() {
  // Verifica Bateria periodicamente
  checkBatteryLevel();

  // Verifica Inatividade para Deep Sleep
  if (millis() - lastActivityTime > INACTIVITY_TIMEOUT_MS) {
    enterDeepSleep();
  }

  // Máquina de Estados de Conexão
  if (doConnect == true) {
    if (connectToServer()) {
      Serial.println("Conexão estabelecida com sucesso.");
    } else {
      Serial.println("Falha na conexão. Tentando novamente...");
      // Se falhar, garante que vamos escanear novamente
      doScan = true;
    }
    doConnect = false;
  }

  unsigned long currentMillis = millis();

  // --- Lógica do LED (Prioridades) ---
  // 1. Bateria Fraca: Pisca muito rápido (Strobe)
  // 2. Conectado Modo Chave: Pisca lento
  // 3. Conectado Modo Progressivo: Aceso
  // 4. Desconectado: Apagado (exceto se bateria fraca, opcionalmente)
  
  if (isLowBattery) {
    // Pisca rápido (200ms) alerta de bateria
    if ((currentMillis / 100) % 2 == 0) {
      digitalWrite(PIN_LED, HIGH);
    } else {
      digitalWrite(PIN_LED, LOW);
    }
  } else if (connected) {
    if (operatingMode == 1) {
      // Modo Chave: Pisca lento (1s)
      if ((currentMillis / 500) % 2 == 0) {
        digitalWrite(PIN_LED, HIGH);
      } else {
        digitalWrite(PIN_LED, LOW);
      }
    } else {
      // Modo Progressivo: Aceso fixo
      digitalWrite(PIN_LED, HIGH);
    }
  } else {
    // Desconectado e bateria OK
    digitalWrite(PIN_LED, LOW);
  }

  // Leitura do Sensor (sempre necessária para detectar troca de modo)
  if (currentMillis - lastSendTime >= SEND_INTERVAL) {
      
    int rawValue = analogRead(PIN_ADC);
    
    // Mapeamento e Calibração
    int percentValue = map(rawValue, ADC_MIN, ADC_MAX, 0, 100);
    percentValue = constrain(percentValue, 0, 100);

    // Atualiza timer de inatividade se houver movimento significativo (> histerese ou pressionado)
    if (percentValue > 5) { // Considera "ativo" se pedal estiver > 5% pressionado
        lastActivityTime = currentMillis;
    }

    // Verifica se usuário quer trocar de modo (3 pisadas)
    checkModeSwitch(percentValue);

    // Se conectado, envia dados
    if (connected) {
      String command = "";
      
      if (operatingMode == 0) { // Modo Progressivo
        // Verifica histerese para evitar flood de dados repetidos
        if (abs(percentValue - lastSentValue) >= HISTERESE || (percentValue == 0 && lastSentValue != 0) || (percentValue == 100 && lastSentValue != 100)) {
          command = "P" + String(percentValue);
          lastSentValue = percentValue;
        }
      } 
      else if (operatingMode == 1) { // Modo Chave (Relé)
        // Define limiar de acionamento (ex: 50%)
        int switchState = (percentValue > 50) ? 100 : 0;
        
        if (switchState != lastSentValue) {
           command = "C" + String(switchState);
           lastSentValue = switchState;
        }
      }

      // Envia se houver novo comando
      if (command != "") {
        if (pRemoteCharacteristic->canWrite()) {
            pRemoteCharacteristic->writeValue(command.c_str(), command.length());
            Serial.print("Enviado: ");
            Serial.println(command);
            lastSendTime = currentMillis;
        }
      }
    }
  } else if(doScan && !connected){
    // Se perdeu conexão ou falhou, reinicia o scan para reconectar
    BLEDevice::getScan()->start(1); 
  }
  
  delay(10); // Pequeno delay para estabilidade do loop
}

#include <Arduino.h>
#include <BLEDevice.h>
#include <BLEUtils.h>
#include <BLEScan.h>
#include <BLEAdvertisedDevice.h>
#include <Preferences.h>

// --- Configurações do Hardware ---
#define PIN_ADC 34          // Pino do Potenciômetro/Sensor Hall
#define PIN_LED 2           // LED Built-in para status (opcional)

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

// --- Protótipos ---
void updateLedStatus();
void toggleOperatingMode();
void checkModeSwitch(int percentValue);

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

  // Feedback visual do modo:
  // Modo 0 (Progressivo): LED Aceso Fixo
  // Modo 1 (Chave): LED Piscando (implementado no loop) ou Apagado.
  // Vamos usar: Aceso = Progressivo, Piscando Lento = Chave.
  if (operatingMode == 0) {
     digitalWrite(PIN_LED, HIGH);
  }
  // Se for modo 1, o loop cuidará de piscar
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

void setup() {
  Serial.begin(115200);
  pinMode(PIN_ADC, INPUT);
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
}

void loop() {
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

  // Pisca LED se estiver no modo Chave e conectado
  if (connected && operatingMode == 1) {
    if ((currentMillis / 500) % 2 == 0) {
      digitalWrite(PIN_LED, HIGH);
    } else {
      digitalWrite(PIN_LED, LOW);
    }
  } else if (connected && operatingMode == 0) {
      digitalWrite(PIN_LED, HIGH); // Garante aceso no modo progressivo
  }

  // Leitura do Sensor (sempre necessária para detectar troca de modo)
  if (currentMillis - lastSendTime >= SEND_INTERVAL) {
      
    int rawValue = analogRead(PIN_ADC);
    
    // Mapeamento e Calibração
    int percentValue = map(rawValue, ADC_MIN, ADC_MAX, 0, 100);
    percentValue = constrain(percentValue, 0, 100);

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

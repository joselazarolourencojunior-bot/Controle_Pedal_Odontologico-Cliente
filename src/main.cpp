#include <Arduino.h>
#include <BLEDevice.h>
#include <BLEUtils.h>
#include <BLEScan.h>
#include <BLEAdvertisedDevice.h>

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

// Modo de Operação: 0 = Progressivo (Motor de Passo), 1 = Chave (Relé)
#define OPERATING_MODE 0 

// --- Callback do Cliente ---
class MyClientCallback : public BLEClientCallbacks {
  void onConnect(BLEClient* pclient) {
    connected = true;
    Serial.println("Conectado ao Servidor BLE!");
    digitalWrite(PIN_LED, HIGH); // Liga LED ao conectar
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
  return true;
}

void setup() {
  Serial.begin(115200);
  pinMode(PIN_ADC, INPUT);
  pinMode(PIN_LED, OUTPUT);
  
  Serial.println("Iniciando Cliente BLE - Pedal Odontológico...");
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

  // Se conectado, lê sensor e envia dados
  if (connected) {
    unsigned long currentMillis = millis();

    // Controle de fluxo (não bloqueante)
    if (currentMillis - lastSendTime >= SEND_INTERVAL) {
      
      int rawValue = analogRead(PIN_ADC);
      
      // Mapeamento e Calibração
      // Nota: ESP32 ADC não é linear nas pontas. 
      // Para maior precisão, pode-se usar lookup table ou polinômio, mas map() é suficiente para MVP.
      int percentValue = map(rawValue, ADC_MIN, ADC_MAX, 0, 100);
      
      // Garante limites 0-100
      percentValue = constrain(percentValue, 0, 100);

      // Lógica de Envio baseada no Modo
      String command = "";
      
      #if OPERATING_MODE == 0 // Modo Progressivo
        // Verifica histerese para evitar flood de dados repetidos
        if (abs(percentValue - lastSentValue) >= HISTERESE || (percentValue == 0 && lastSentValue != 0) || (percentValue == 100 && lastSentValue != 100)) {
          command = "P" + String(percentValue);
          lastSentValue = percentValue;
        }
      #elif OPERATING_MODE == 1 // Modo Chave (Relé)
        // Define limiar de acionamento (ex: 50%)
        int switchState = (percentValue > 50) ? 100 : 0;
        
        if (switchState != lastSentValue) {
           command = "C" + String(switchState);
           lastSentValue = switchState;
        }
      #endif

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
  } else if(doScan){
    // Se perdeu conexão ou falhou, reinicia o scan para reconectar
    // Usa scan curto (1s) para não bloquear por muito tempo, mas manter a busca ativa
    BLEDevice::getScan()->start(1); 
  }
  
  delay(10); // Pequeno delay para estabilidade do loop
}

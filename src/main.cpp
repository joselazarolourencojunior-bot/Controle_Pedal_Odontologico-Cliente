#include <Arduino.h>
#include <BLEDevice.h>
#include <BLEUtils.h>
#include <BLEScan.h>
#include <BLEAdvertisedDevice.h>
#include <Preferences.h>

// --- CONFIGURAÇÕES DO SERVIDOR (Válvula) ---
// Endereço MAC do servidor (Válvula) - DEVE SER AJUSTADO PARA O SEU DISPOSITIVO
// Use um scanner BLE no celular (nRF Connect) para descobrir o MAC da válvula
static BLEAddress serverAddress("24:d7:eb:87:0a:e2"); // MAC DA VÁLVULA

// UUIDs do Serviço e Característica (Copiados do Servidor firmware_server_valve.ino)
static BLEUUID serviceUUID("4fafc201-1fb5-459e-8fcc-c5c9c331914b"); 
static BLEUUID charUUID("beb5483e-36e1-4688-b7f5-ea07361b26a8");

// --- VARIÁVEIS GLOBAIS ---
boolean doConnect = false;
boolean connected = false;
boolean doScan = false;
BLERemoteCharacteristic* pRemoteCharacteristic;
BLEAdvertisedDevice* myDevice;
BLEClient* pClient = nullptr;

Preferences preferences;
int operatingMode = 0; // 0 = Progressivo, 1 = Chave (On/Off)

// Pinos do Pedal (Entradas)
// (Removidos conforme solicitação: Direita, Esquerda, Cima, Baixo não existem)

// Pinos do Joystick (Analógicos)
// ESP32 Padrão: ADC1 é necessário para usar junto com Bluetooth
const int PIN_JOYSTICK_X = 34; // D34 (ADC1_CH6) - SEGURO
const int PIN_JOYSTICK_Y = 35; // D35 (ADC1_CH7) - SEGURO

// Estado do Pedal
struct PedalState {
  int joyX;
  int joyY;
};

PedalState currentState;
unsigned long lastActivityTime = 0;
const unsigned long TIMEOUT_MS = 5000; // Tempo para desconectar se ocioso (opcional)

// --- CALLBACKS BLE ---
class MyClientCallback : public BLEClientCallbacks {
  void onConnect(BLEClient* pclient) {
    connected = true;
    Serial.println(" - onConnect");
  }

  void onDisconnect(BLEClient* pclient) {
    connected = false;
    Serial.println(" - onDisconnect");
    // Tenta reconectar imediatamente
    doConnect = true; 
  }
};

// --- FUNÇÃO DE CONEXÃO ---
bool connectToServer() {
    Serial.print("Conectando a ");
    Serial.println(myDevice->getAddress().toString().c_str());

    if (pClient != nullptr) {
        delete pClient; // Limpa cliente antigo se existir
        pClient = nullptr;
    }

    pClient = BLEDevice::createClient();
    if (!pClient) {
        Serial.println("Falha ao criar cliente BLE.");
        return false;
    }

    Serial.println(" - Cliente criado");
    pClient->setClientCallbacks(new MyClientCallback());

    // Conecta ao servidor remoto
    if (!pClient->connect(myDevice)) {
        Serial.println(" - Falha ao conectar ao servidor.");
        return false;
    }
    Serial.println(" - Conectado ao servidor");

    // Obtém referência ao serviço
    BLERemoteService* pRemoteService = pClient->getService(serviceUUID);
    if (pRemoteService == nullptr) {
      // Serial.print("Falha ao encontrar serviço UUID: "); // Comentado
      // Serial.println(serviceUUID.toString().c_str()); // Comentado
      pClient->disconnect();
      return false;
    }
    // Serial.println(" - Serviço encontrado"); // Comentado

    // Obtém referência à característica
    pRemoteCharacteristic = pRemoteService->getCharacteristic(charUUID);
    if (pRemoteCharacteristic == nullptr) {
      // Serial.print("Falha ao encontrar característica UUID: "); // Comentado
      // Serial.println(charUUID.toString().c_str()); // Comentado
      pClient->disconnect();
      return false;
    }
    // Serial.println(" - Característica encontrada"); // Comentado

    if(pRemoteCharacteristic->canWrite()) {
      Serial.println(" - Pode escrever na característica");
    }

    return true;
}

// --- CALLBACK DE SCAN ---
class MyAdvertisedDeviceCallbacks: public BLEAdvertisedDeviceCallbacks {
  void onResult(BLEAdvertisedDevice advertisedDevice) {
    // Serial.print("Dispositivo BLE encontrado: ");
    // Serial.println(advertisedDevice.toString().c_str());

    // Verifica se é o nosso servidor alvo pelo MAC Address
    if (advertisedDevice.getAddress().equals(serverAddress)) {
      Serial.println("Servidor alvo encontrado!");
      BLEDevice::getScan()->stop();
      myDevice = new BLEAdvertisedDevice(advertisedDevice);
      doConnect = true;
      doScan = true;
    }
  }
};

void setup() {
  Serial.begin(115200);
  delay(2000);
  Serial.println("=== INICIANDO SETUP (BLE STANDARD) ===");

  // Configuração dos Pinos
  // (Removidos pinos digitais)
  
  // NVS e MAC Spoofing desativados para estabilidade
  operatingMode = 0; // Fixa modo Progressivo

  Serial.println("Iniciando Cliente BLE (Standard) - Pedal Odontológico...");
  
  BLEDevice::init("Pedal_Cliente");
  
  // Inicia Scanner para encontrar o servidor
  BLEScan* pBLEScan = BLEDevice::getScan();
  pBLEScan->setAdvertisedDeviceCallbacks(new MyAdvertisedDeviceCallbacks());
  pBLEScan->setInterval(1349);
  pBLEScan->setWindow(449);
  pBLEScan->setActiveScan(true);
  pBLEScan->start(5, false);
}

void loop() {
  // Se a flag de conexão estiver ativa, tenta conectar
  if (doConnect == true) {
    // Reduzindo log excessivo: só mostra que está tentando se tiver passado algum tempo
    static unsigned long lastConnectTry = 0;
    if (millis() - lastConnectTry > 2000) {
      if (connectToServer()) {
        Serial.println(">>> CONEXAO ESTABELECIDA COM SUCESSO! <<<");
      } else {
        // Serial.println("Falha na conexão..."); // Comentado para limpar tela
      }
      lastConnectTry = millis();
    }
    doConnect = false;
  }

  // --- LEITURA DOS SENSORES (Independente da Conexão) ---
  // Leitura do Eixo X (GPIO 34)
  currentState.joyX = analogRead(PIN_JOYSTICK_X);
  currentState.joyY = analogRead(PIN_JOYSTICK_Y);

  // --- LÓGICA DE TROCA DE MODO: 3 TOQUES RÁPIDOS NO PEDAL (ACELERADOR) ---
  static unsigned long lastTapTime = 0;
  static int tapCount = 0;
  static bool wasPressed = false;
  
  // Leitura do Eixo X (GPIO 34)
  int pedalRaw = currentState.joyX; 
  
  // Calibração para Tensão de 0V a 3.1V
  const int AD_MIN = 0;    // 0V
  const int AD_MAX = 3845; // 3.1V (Aprox no ESP32, pode variar)
  const int DEADZONE = 150; // Zona morta inicial

  // Considera "pressionado" se passar de 10% do curso
  bool isPressedNow = (pedalRaw > (AD_MAX * 0.1)); 
  
  if (isPressedNow && !wasPressed) { // Borda de subida (Press)
      unsigned long now = millis();
      if (now - lastTapTime < 1000) { // Intervalo máximo entre toques (1s)
          tapCount++;
      } else {
          tapCount = 1; // Reset se demorou muito
      }
      lastTapTime = now;
      
      if (tapCount >= 3) {
          // 3 toques detectados! Troca o modo.
          operatingMode = !operatingMode; 
          Serial.print("MODO ALTERADO PARA: ");
          Serial.println(operatingMode == 0 ? "PROGRESSIVO" : "ON/OFF");
          tapCount = 0; // Reset
          delay(1000); // Pausa para evitar detecção múltipla
      }
  }
  wasPressed = isPressedNow; // Atualiza estado anterior

  // Tratamento do valor bruto para envio
  if (pedalRaw < AD_MIN) pedalRaw = AD_MIN;
  if (pedalRaw > AD_MAX) pedalRaw = AD_MAX;
  
  // Aplica zona morta no início
  int valorParaMap = pedalRaw;
  if (valorParaMap < DEADZONE) valorParaMap = 0;

  int pedalPercent = 0;
  String dataPacket = "";

  if (operatingMode == 0) { 
       // --- MODO PROGRESSIVO (0 a 100%) ---
       pedalPercent = map(valorParaMap, 0, AD_MAX, 0, 100);
       if (pedalPercent < 0) pedalPercent = 0;
       if (pedalPercent > 100) pedalPercent = 100;
       dataPacket = "P" + String(pedalPercent);
   } else {
       // --- MODO CHAVE (ON/OFF) ---
       int threshold = AD_MAX / 2; // 50%
       if (pedalRaw > threshold) {
           pedalPercent = 100;
       } else {
           pedalPercent = 0;
       }
       dataPacket = "C" + String(pedalPercent);
   }

  // --- LOG DE DEBUG PERIÓDICO E REATIVO ---
   // 1. Mostra status periodicamente (a cada 2 segundos) para heartbeat
   static unsigned long lastLogTime = 0;
   if (millis() - lastLogTime > 2000) {
       Serial.printf("STATUS: [ADC: %d] [Modo: %s] [Pacote: %s] [Conectado: %s]\n", 
           currentState.joyX, 
           operatingMode == 0 ? "PROG" : "ON/OFF", 
           dataPacket.c_str(),
           connected ? "SIM" : "NAO");
       lastLogTime = millis();
   }

   // 2. Mostra status IMEDIATAMENTE se houver mudança no pacote enviado
   static String lastSentPacket = "";
   if (!dataPacket.equals(lastSentPacket)) {
       Serial.println(">>> MUDANÇA DETECTADA NO PEDAL <<<");
       Serial.printf("    ADC: %d -> ENVIANDO: %s (Modo: %s)\n", 
           currentState.joyX, 
           dataPacket.c_str(), 
           operatingMode == 0 ? "Progressivo" : "On/Off");
       Serial.println("----------------------------------------");
       lastSentPacket = dataPacket;
   }

   // Se conectado, lê sensores e envia dados
  if (connected) {
    // Envia para o servidor
    if (pRemoteCharacteristic != nullptr && pClient->isConnected()) {
        // BLEDevice nativo usa writeValue com uint8_t*
        pRemoteCharacteristic->writeValue((uint8_t*)dataPacket.c_str(), dataPacket.length(), false);
        
        // --- LOG DE DADOS ENVIADOS ---
        Serial.print("TX BLE >> ");
        Serial.println(dataPacket);
        // -----------------------------

        lastActivityTime = millis();
    } else {
        connected = false;
        doConnect = true; // Tenta reconectar
    }

    delay(50); // Taxa de atualização ~20Hz
  } else if(!doScan && !doConnect) {
      // Se desconectou e não está escaneando, reinicia o scan
      BLEDevice::getScan()->start(0); 
  }
}

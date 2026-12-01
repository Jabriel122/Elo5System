// ESP DO NFC DA PORTA DA SALA - leitor de cartão + botão de saída + LEDs verde/vermelho.
// O ESP só publica o que aconteceu; quem decide se o cartão pode passar é o servidor (server.js),
// que responde por MQTT. Verde = permitido, vermelho = negado/bloqueado pelo administrador.

#include <WiFi.h>
#include <PubSubClient.h>
#include <SPI.h>
#include <MFRC522.h>

// ---------- Rede e MQTT ----------
// No Wokwi a rede é sempre "Wokwi-GUEST" (sem senha, canal 6).
// No ESP32 real, troque pelo nome e senha do seu WiFi.
const char* WIFI_SSID = "Wokwi-GUEST";
const char* WIFI_PASS = "";

const char* MQTT_HOST = "broker.hivemq.com";
const uint16_t MQTT_PORT = 1883;
// Precisam ser IGUAIS aos do server.js
const char* MQTT_TOPIC_EVENTOS  = "elo5-system/nfc/eventos";      // este ESP publica aqui
const char* MQTT_TOPIC_RESPOSTA = "elo5-system/nfc/resposta";   // o servidor responde aqui

// ---------- Pinos ----------
// Leitor RC522 nos pinos SPI padrão do ESP32
const int PIN_RFID_SS  = 5;    // pino "SDA" do módulo
const int PIN_RFID_RST = 21;
// SCK = 18, MISO = 19, MOSI = 23 (padrão, não precisa configurar)

const int PIN_BOTAO_SAIDA = 4;  // botão "para sair da sala": liga o pino ao GND

const int PIN_LED_VERDE    = 26;   // acesso permitido (com resistor de 220 ohms até o GND)
const int PIN_LED_VERMELHO = 27;   // acesso negado/bloqueado (com resistor de 220 ohms até o GND)

const unsigned long LED_MS = 2500;        // quanto tempo o LED fica aceso
const unsigned long RESPOSTA_MAX_MS = 3000;  // sem resposta do servidor = tratado como negado

WiFiClient wifiClient;
PubSubClient mqtt(wifiClient);
MFRC522 rfid(PIN_RFID_SS, PIN_RFID_RST);

unsigned long ultimaLeituraCartao = 0;

// Estado da última leitura, esperando a resposta do servidor
char ultimoUid[24] = "";
bool aguardandoResposta = false;
unsigned long publicadoEm = 0;

// LED aceso agora (0 = nenhum)
unsigned long ledApagaEm = 0;

// O botão usa interrupção para não perder cliques rápidos
volatile bool botaoSaidaFlag = false;
volatile unsigned long ultimoBotaoMs = 0;

void IRAM_ATTR aoApertarBotaoSaida() {
  unsigned long agora = millis();
  if (agora - ultimoBotaoMs > 300) {  // debounce
    botaoSaidaFlag = true;
    ultimoBotaoMs = agora;
  }
}

void acenderLed(bool permitido) {
  digitalWrite(PIN_LED_VERDE, permitido ? HIGH : LOW);
  digitalWrite(PIN_LED_VERMELHO, permitido ? LOW : HIGH);
  ledApagaEm = millis() + LED_MS;
}

void apagarLeds() {
  digitalWrite(PIN_LED_VERDE, LOW);
  digitalWrite(PIN_LED_VERMELHO, LOW);
  ledApagaEm = 0;
}

// Chega a resposta do servidor: {"uid":"01:02:03:04","permitido":true}
void aoReceber(char* topico, byte* payload, unsigned int tamanho) {
  if (!aguardandoResposta) return;                  // ninguém pediu: ignora
  char texto[128];
  unsigned int n = tamanho < sizeof(texto) - 1 ? tamanho : sizeof(texto) - 1;
  memcpy(texto, payload, n);
  texto[n] = '\0';

  if (strstr(texto, ultimoUid) == NULL) return;      // resposta de outro cartão

  bool permitido = strstr(texto, "\"permitido\":true") != NULL;
  aguardandoResposta = false;
  acenderLed(permitido);
  Serial.printf("[%s] Servidor respondeu: %s\n", "SALA", permitido ? "PERMITIDO (LED verde)" : "NEGADO (LED vermelho)");
}

void conectarWiFi() {
  if (WiFi.status() == WL_CONNECTED) return;
  Serial.print("[WiFi] Conectando");
  WiFi.begin(WIFI_SSID, WIFI_PASS, 6);
  while (WiFi.status() != WL_CONNECTED) {
    delay(300);
    Serial.print(".");
  }
  Serial.println(" OK");
}

void conectarMqtt() {
  while (!mqtt.connected()) {
    Serial.print("[MQTT] Conectando...");
    String id = "elo5-nfc-sala-" + String((uint32_t)esp_random(), HEX);
    if (mqtt.connect(id.c_str())) {
      Serial.println(" OK");
      mqtt.subscribe(MQTT_TOPIC_RESPOSTA);
    } else {
      Serial.printf(" falhou (rc=%d), tentando de novo em 2s\n", mqtt.state());
      delay(2000);
    }
  }
}

// Retorna true e preenche 'uid' (ex: "AA:BB:CC:DD") quando um cartão novo é aproximado.
// 'uid' precisa ter pelo menos 24 bytes (cabe UID de até 7 bytes).
bool lerCartao(char* uid, size_t tamanho) {
  if (millis() - ultimaLeituraCartao < 1500) return false;  // evita leituras repetidas
  if (!rfid.PICC_IsNewCardPresent() || !rfid.PICC_ReadCardSerial()) return false;

  uid[0] = '\0';
  for (byte i = 0; i < rfid.uid.size; i++) {
    char parte[4];
    snprintf(parte, sizeof(parte), i == 0 ? "%02X" : ":%02X", rfid.uid.uidByte[i]);
    strncat(uid, parte, tamanho - strlen(uid) - 1);
  }

  rfid.PICC_HaltA();
  rfid.PCD_StopCrypto1();
  ultimaLeituraCartao = millis();
  return true;
}

void setup() {
  Serial.begin(115200);

  pinMode(PIN_LED_VERDE, OUTPUT);
  pinMode(PIN_LED_VERMELHO, OUTPUT);
  // teste rápido dos LEDs ao ligar
  digitalWrite(PIN_LED_VERDE, HIGH);
  digitalWrite(PIN_LED_VERMELHO, HIGH);
  delay(300);
  apagarLeds();
  pinMode(PIN_BOTAO_SAIDA, INPUT_PULLUP);
  attachInterrupt(digitalPinToInterrupt(PIN_BOTAO_SAIDA), aoApertarBotaoSaida, FALLING);

  SPI.begin();
  rfid.PCD_Init();
  byte versao = rfid.PCD_ReadRegister(MFRC522::VersionReg);
  Serial.printf("[NFC SALA] Leitor RC522 versao 0x%02X%s\n", versao,
                (versao == 0x00 || versao == 0xFF) ? " (NAO DETECTADO - confira a fiacao)" : "");

  mqtt.setServer(MQTT_HOST, MQTT_PORT);
  mqtt.setCallback(aoReceber);
}

void loop() {
  conectarWiFi();
  conectarMqtt();
  mqtt.loop();

  char cartaoUid[24];
  bool novoCartao = lerCartao(cartaoUid, sizeof(cartaoUid));

  bool botaoSaida = botaoSaidaFlag;
  botaoSaidaFlag = false;

  // Só publica quando acontece alguma coisa
  if (novoCartao || botaoSaida) {
    if (novoCartao) Serial.printf("[NFC] Cartao lido: %s\n", cartaoUid);
    if (botaoSaida) Serial.println("[BOTAO] Saida da sala solicitada");

    char cartaoJson[48] = "";
    if (novoCartao) snprintf(cartaoJson, sizeof(cartaoJson), "\"cartao_uid\":\"%s\"", cartaoUid);

    char payload[96];
    snprintf(payload, sizeof(payload), "{%s%s%s}",
             cartaoJson,
             (novoCartao && botaoSaida) ? "," : "",
             botaoSaida ? "\"botao_saida\":true" : "");

    bool ok = mqtt.publish(MQTT_TOPIC_EVENTOS, payload);
    Serial.printf("[MQTT] %s -> %s\n", ok ? "enviado" : "FALHOU", payload);

    if (novoCartao) {
      // fica esperando o servidor dizer se pode passar
      strncpy(ultimoUid, cartaoUid, sizeof(ultimoUid) - 1);
      ultimoUid[sizeof(ultimoUid) - 1] = '\0';
      aguardandoResposta = true;
      publicadoEm = millis();
      apagarLeds();
    }
  }

  // O servidor não respondeu a tempo: pisca o vermelho (na dúvida, não libera)
  if (aguardandoResposta && millis() - publicadoEm > RESPOSTA_MAX_MS) {
    aguardandoResposta = false;
    Serial.println("[MQTT] Sem resposta do servidor: acesso NEGADO");
    for (int i = 0; i < 3; i++) {
      digitalWrite(PIN_LED_VERMELHO, HIGH); delay(150);
      digitalWrite(PIN_LED_VERMELHO, LOW);  delay(150);
    }
  }

  // Apaga o LED depois de um tempo
  if (ledApagaEm != 0 && (long)(millis() - ledApagaEm) >= 0) apagarLeds();

  delay(50);
}

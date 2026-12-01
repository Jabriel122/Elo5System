// ESP DO RACK - sensores (PIR, porta, ultrassônico, DHT22) + leitor NFC da porta do rack + LEDs.
//
// Os sensores e a lógica de envio são os mesmos de antes. O NFC é uma SEGUNDA verificação:
//   1. A pessoa aproxima o cartão do leitor do rack; o ESP manda o UID para o servidor.
//   2. O servidor confere (já passou pelo NFC da sala? tem permissão de rack?) e responde por MQTT.
//   3. Permitido -> LED verde acende e a fechadura DESTRANCA.
//      Negado    -> LED vermelho.
//   4. Quando a porta é aberta e depois FECHADA de novo (o slide-switch/MC-38 indica isso),
//      a fechadura TRANCA outra vez e o LED verde apaga.
//      Se ninguém abrir a porta em TEMPO_PARA_ABRIR_MS, ela tranca sozinha.

#include <WiFi.h>
#include <PubSubClient.h>
#include <SPI.h>
#include <MFRC522.h>
#include "DHTesp.h"   // biblioteca "DHT sensor library for ESPx"


// ---------- Rede e MQTT ----------
const char* WIFI_SSID = "Wokwi-GUEST";
const char* WIFI_PASS = "";


const char* MQTT_HOST  = "broker.hivemq.com";
const uint16_t MQTT_PORT = 1883;
// Precisam ser IGUAIS aos do server.js
const char* MQTT_TOPIC          = "elo5-system/sensores/dados";      // sensores
const char* MQTT_TOPIC_NFC      = "elo5-system/nfc/rack/eventos";    // cartão lido no rack
const char* MQTT_TOPIC_RESPOSTA = "elo5-system/nfc/rack/resposta";   // servidor responde aqui


// ---------- Pinos ----------
const int PIN_TRIG         = 5;
const int PIN_ECHO         = 18;
const int PIN_SENSOR_PORTA = 4;
const int PIN_PIR          = 19;
const int PIN_DHT          = 21;  // DHT22: temperatura e umidade da sala

// Leitor RC522. Os pinos SPI padrão (5, 18, 19) já são usados pelos sensores acima,
// então o SPI do leitor usa outros pinos livres do ESP32.
const int PIN_RFID_SCK  = 14;
const int PIN_RFID_MISO = 25;
const int PIN_RFID_MOSI = 13;
const int PIN_RFID_SS   = 33;   // pino "SDA" do módulo
const int PIN_RFID_RST  = 32;

const int PIN_LED_VERDE    = 26;   // cartão com permissão (resistor de 220 ohms até o GND)
const int PIN_LED_VERMELHO = 27;   // cartão sem permissão (resistor de 220 ohms até o GND)
const int PIN_FECHADURA    = 2;    // saída da fechadura (HIGH = destrancada). Ligue aqui o relé/trava real.

const unsigned long TEMPO_PARA_ABRIR_MS = 10000;  // destrancada, mas ninguém abriu: tranca de novo
const unsigned long VERMELHO_MS         = 2500;   // tempo do LED vermelho
const unsigned long RESPOSTA_MAX_MS     = 3000;   // sem resposta do servidor = negado


WiFiClient wifiClient;
PubSubClient mqtt(wifiClient);
DHTesp dht;
MFRC522 rfid(PIN_RFID_SS, PIN_RFID_RST);


unsigned long ultimoEnvio = 0;
bool ultimoPorta = false;
bool ultimoPir   = false;


// Clima da sala (NAN = sem leitura)
float temperaturaC = NAN;
float umidadePct   = NAN;
unsigned long ultimaLeituraClima = 0;
bool climaJaLido = false;


// ---------- NFC / fechadura ----------
unsigned long ultimaLeituraCartao = 0;
char ultimoUid[24] = "";
bool aguardandoResposta = false;
unsigned long publicadoEm = 0;

bool destrancada = false;          // fechadura aberta pelo cartão
bool portaJaAbriu = false;         // depois de destrancar, a porta chegou a abrir?
unsigned long destrancadaEm = 0;

unsigned long vermelhoAte = 0;     // LED vermelho aceso até este instante
bool vermelhoPiscando = false;     // piscando = servidor não respondeu


void destrancar() {
  destrancada = true;
  portaJaAbriu = false;
  destrancadaEm = millis();
  vermelhoAte = 0;
  digitalWrite(PIN_FECHADURA, HIGH);
  Serial.println("[FECHADURA] DESTRANCADA (cartao com permissao)");
}


void trancar(const char* motivo) {
  destrancada = false;
  digitalWrite(PIN_FECHADURA, LOW);
  Serial.printf("[FECHADURA] TRANCADA (%s)\n", motivo);
}


void negar(bool semResposta) {
  vermelhoAte = millis() + VERMELHO_MS;
  vermelhoPiscando = semResposta;
}


// Os LEDs refletem o estado: verde = destrancada, vermelho = último cartão negado
void atualizarLeds() {
  digitalWrite(PIN_LED_VERDE, destrancada ? HIGH : LOW);
  bool vermelho = (long)(vermelhoAte - millis()) > 0 && (!vermelhoPiscando || (millis() / 200) % 2 == 0);
  digitalWrite(PIN_LED_VERMELHO, vermelho ? HIGH : LOW);
}


// Resposta do servidor: {"uid":"01:02:03:04","permitido":true}
void aoReceber(char* topico, byte* payload, unsigned int tamanho) {
  if (!aguardandoResposta) return;                  // ninguém pediu: ignora
  char texto[128];
  unsigned int n = tamanho < sizeof(texto) - 1 ? tamanho : sizeof(texto) - 1;
  memcpy(texto, payload, n);
  texto[n] = '\0';

  if (strstr(texto, ultimoUid) == NULL) return;      // resposta de outro cartão

  aguardandoResposta = false;
  if (strstr(texto, "\"permitido\":true") != NULL) {
    destrancar();
  } else {
    Serial.println("[NFC] Servidor respondeu: NEGADO (LED vermelho)");
    negar(false);
  }
}


// A fechadura volta a trancar quando a porta abre e FECHA de novo (slide-switch), ou por tempo
void controlarFechadura(bool portaAberta) {
  if (!destrancada) return;
  if (portaAberta) portaJaAbriu = true;
  if (portaJaAbriu && !portaAberta) trancar("porta fechada");
  else if (!portaJaAbriu && millis() - destrancadaEm > TEMPO_PARA_ABRIR_MS) trancar("ninguem abriu a porta");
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
    String id = "elo5-esp32-" + String((uint32_t)esp_random(), HEX);
    if (mqtt.connect(id.c_str())) {
      Serial.println(" OK");
      mqtt.subscribe(MQTT_TOPIC_RESPOSTA);
    } else {
      Serial.printf(" falhou (rc=%d), tentando de novo em 2s\n", mqtt.state());
      delay(2000);
    }
  }
}


// Retorna a distância em cm, ou -1 se estiver fora de alcance
float lerDistanciaCm() {
  digitalWrite(PIN_TRIG, LOW);
  delayMicroseconds(2);
  digitalWrite(PIN_TRIG, HIGH);
  delayMicroseconds(10);
  digitalWrite(PIN_TRIG, LOW);


  uint32_t duracao = pulseIn(PIN_ECHO, HIGH, 30000);
  if (duracao == 0) return -1;


  float cm = (duracao * 0.0343f) / 2.0f;
  return (cm > 400.0f) ? -1 : cm;
}


// O DHT22 só aceita uma leitura a cada ~2s, então as leituras ficam guardadas entre uma e outra
void atualizarClima() {
  if (climaJaLido && millis() - ultimaLeituraClima < 2000) return;
  ultimaLeituraClima = millis();
  climaJaLido = true;


  TempAndHumidity leitura = dht.getTempAndHumidity();
  if (dht.getStatus() != DHTesp::ERROR_NONE) {
    temperaturaC = NAN;
    umidadePct = NAN;
    Serial.printf("[DHT] Erro na leitura: %s\n", dht.getStatusString());
    return;
  }


  temperaturaC = leitura.temperature;
  umidadePct = leitura.humidity;
}


// Escreve um número no JSON: "24.5" ou "null" quando não há leitura
void numeroJson(char* destino, size_t tamanho, float valor) {
  if (isnan(valor)) snprintf(destino, tamanho, "null");
  else snprintf(destino, tamanho, "%.1f", valor);
}


void setup() {
  Serial.begin(115200);


  pinMode(PIN_TRIG, OUTPUT);
  pinMode(PIN_ECHO, INPUT);
  pinMode(PIN_SENSOR_PORTA, INPUT_PULLUP);
  pinMode(PIN_PIR, INPUT);

  pinMode(PIN_LED_VERDE, OUTPUT);
  pinMode(PIN_LED_VERMELHO, OUTPUT);
  pinMode(PIN_FECHADURA, OUTPUT);
  digitalWrite(PIN_FECHADURA, LOW);   // começa trancada
  // teste rápido dos LEDs ao ligar
  digitalWrite(PIN_LED_VERDE, HIGH);
  digitalWrite(PIN_LED_VERMELHO, HIGH);
  delay(300);
  atualizarLeds();


  dht.setup(PIN_DHT, DHTesp::DHT22);

  SPI.begin(PIN_RFID_SCK, PIN_RFID_MISO, PIN_RFID_MOSI, PIN_RFID_SS);
  rfid.PCD_Init();
  byte versao = rfid.PCD_ReadRegister(MFRC522::VersionReg);
  Serial.printf("[NFC RACK] Leitor RC522 versao 0x%02X%s\n", versao,
                (versao == 0x00 || versao == 0xFF) ? " (NAO DETECTADO - confira a fiacao)" : "");


  mqtt.setServer(MQTT_HOST, MQTT_PORT);
  mqtt.setCallback(aoReceber);
}


void loop() {
  conectarWiFi();
  conectarMqtt();
  mqtt.loop();


  // --- Leituras ---
  bool portaAberta = (digitalRead(PIN_SENSOR_PORTA) == HIGH);
  bool pirMovimento = (digitalRead(PIN_PIR) == HIGH);
  float distanciaCm = lerDistanciaCm();
  atualizarClima();


  // --- NFC da porta do rack ---
  char cartaoUid[24];
  if (lerCartao(cartaoUid, sizeof(cartaoUid))) {
    char payloadNfc[64];
    snprintf(payloadNfc, sizeof(payloadNfc), "{\"cartao_uid\":\"%s\"}", cartaoUid);
    bool ok = mqtt.publish(MQTT_TOPIC_NFC, payloadNfc);
    Serial.printf("[NFC] Cartao lido: %s | [MQTT] %s\n", cartaoUid, ok ? "enviado" : "FALHOU");

    strncpy(ultimoUid, cartaoUid, sizeof(ultimoUid) - 1);
    ultimoUid[sizeof(ultimoUid) - 1] = '\0';
    aguardandoResposta = true;
    publicadoEm = millis();
  }
  if (aguardandoResposta && millis() - publicadoEm > RESPOSTA_MAX_MS) {
    aguardandoResposta = false;
    Serial.println("[NFC] Sem resposta do servidor: acesso NEGADO");
    negar(true);   // na dúvida, não libera
  }
  controlarFechadura(portaAberta);
  atualizarLeds();


  // --- Monitor Serial ---
  Serial.print("[PORTA] ");
  Serial.print(portaAberta ? "ALERTA: Porta ABERTA! | " : "Status: Fechada       | ");
  Serial.print("[FECHADURA] ");
  Serial.print(destrancada ? "destrancada | " : "trancada | ");
  Serial.print("[PIR] ");
  Serial.print(pirMovimento ? "Movimento | " : "Sem movimento | ");
  Serial.print("[DISTANCIA] ");
  if (distanciaCm < 0) Serial.print("Fora de alcance | ");
  else Serial.printf("%.1f cm | ", distanciaCm);
  Serial.print("[CLIMA] ");
  if (isnan(temperaturaC)) Serial.println("sem leitura");
  else Serial.printf("%.1f C / %.0f %%\n", temperaturaC, umidadePct);


  // --- Envio: a cada 1s, ou na hora se a porta/PIR mudar de estado ---
  bool mudou = (portaAberta != ultimoPorta) || (pirMovimento != ultimoPir);
  if (mudou || millis() - ultimoEnvio >= 1000) {
    char distanciaJson[16], temperaturaJson[16], umidadeJson[16];
    numeroJson(distanciaJson, sizeof(distanciaJson), distanciaCm < 0 ? NAN : distanciaCm);
    numeroJson(temperaturaJson, sizeof(temperaturaJson), temperaturaC);
    numeroJson(umidadeJson, sizeof(umidadeJson), umidadePct);


    char payload[192];
    snprintf(payload, sizeof(payload),
             "{\"porta_aberta\":%s,\"distancia_cm\":%s,\"pir_movimento\":%s,\"temperatura_c\":%s,\"umidade_pct\":%s}",
             portaAberta ? "true" : "false",
             distanciaJson,
             pirMovimento ? "true" : "false",
             temperaturaJson,
             umidadeJson);


    bool ok = mqtt.publish(MQTT_TOPIC, payload);
    Serial.printf("[MQTT] %s -> %s\n", ok ? "enviado" : "FALHOU", payload);


    ultimoEnvio = millis();
    ultimoPorta = portaAberta;
    ultimoPir   = pirMovimento;
  }


  delay(100);
}

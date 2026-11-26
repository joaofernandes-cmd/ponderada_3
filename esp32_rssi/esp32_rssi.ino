#include "inteli_broker.h" // Linha obrigatória - Não alterar biblioteca

// =====================================================================
//  Ponderada — Medição do sinal Wi-Fi (RSSI) com ESP32 + MQTT
// ---------------------------------------------------------------------
//  Como funciona:
//  • A biblioteca inteli_broker.h já lê o RSSI (WiFi.RSSI()) e publica a
//    cada 5 s no tópico  inteli/iot/<ID>/telemetria , em JSON:
//      {"device":94,"seq":12,"rssi":-58,"uptime_ms":61000,"reconnects":1}
//  • Este sketch se inscreve no PRÓPRIO tópico de telemetria. Quando o
//    broker devolve a mensagem, o sketch imprime no Monitor Serial
//    exatamente o valor que foi publicado. Assim, Serial e dashboard
//    mostram o mesmo número (e cada linha prova que o broker recebeu).
//  • Se as publicações pararem (blindagem, queda de Wi-Fi/MQTT), o
//    sketch avisa no Serial e avisa de novo quando elas voltam.
//
//  Monitor Serial: 115200 baud.
// =====================================================================

// ── Ajustes ───────────────────────────────────────────────────────────
#define MEU_ID            94      // mesmo número usado no begin() abaixo
#define LED_PIN           2       // LED azul da placa (DevKit). -1 desliga
#define ALERTA_SEM_DADOS  12000   // ms sem publicação → considera interrupção
#define REPETE_ALERTA     5000    // ms entre avisos enquanto estiver sem dados

char          topicoTelemetria[64];
unsigned long ultimaPublicacao = 0;   // millis() da última amostra confirmada
unsigned long ultimoAviso      = 0;
unsigned long ledDesligaEm     = 0;
bool          semDados         = false;
long          ultimosReconnects = -1;

// Lê um número inteiro do JSON:  "chave":valor
long lerCampo(const String& json, const char* chave) {
    String k = String("\"") + chave + "\":";
    int i = json.indexOf(k);
    if (i < 0) return 0;
    return json.substring(i + k.length()).toInt();
}

const char* qualidade(long rssi) {
    if (rssi >= -55) return "excelente";
    if (rssi >= -67) return "bom";
    if (rssi >= -75) return "razoavel";
    if (rssi >= -85) return "fraco";
    return "muito fraco";
}

const char* estadoWifi() {
    switch (WiFi.status()) {
        case WL_CONNECTED:      return "conectado";
        case WL_NO_SSID_AVAIL:  return "rede nao encontrada";
        case WL_CONNECT_FAILED: return "falha de conexao";
        case WL_CONNECTION_LOST:return "conexao perdida";
        case WL_DISCONNECTED:   return "desconectado";
        default:                return "aguardando";
    }
}

// Chamado quando o broker devolve a telemetria publicada por este ESP
void aoReceberTelemetria(String topico, String msg) {
    unsigned long agora = millis();
    long rssi       = lerCampo(msg, "rssi");
    long seq        = lerCampo(msg, "seq");
    long reconnects = lerCampo(msg, "reconnects");

    if (semDados) {
        Serial.printf("[RETOMADA] Publicacoes voltaram apos %.1f s sem dados\n",
                      (agora - ultimaPublicacao) / 1000.0);
        semDados = false;
    }
    if (ultimosReconnects >= 0 && reconnects > ultimosReconnects) {
        Serial.printf("[INFO] Wi-Fi foi reconectado (total de conexoes: %ld)\n", reconnects);
    }
    ultimosReconnects = reconnects;
    ultimaPublicacao  = agora;

    Serial.printf("[RSSI] amostra #%-4ld  %4ld dBm  (%s)  t=%.1f s  -> publicado em %s\n",
                  seq, rssi, qualidade(rssi), agora / 1000.0, topico.c_str());

    if (LED_PIN >= 0) { digitalWrite(LED_PIN, HIGH); ledDesligaEm = agora + 80; }
}

void setup() {
    InteliBroker.begin(94); // Linha obrigatória (altere apenas o número para o ID que está anotado em seu ESP32)
    // ESPs da turma: 81-120
    // Grupo 1: 81-88 / Grupo 2: 89-96 / Grupo 3: 97-104 / Grupo 4: 105-112 / Grupo 5: 113-120

    if (LED_PIN >= 0) pinMode(LED_PIN, OUTPUT);

    snprintf(topicoTelemetria, sizeof(topicoTelemetria),
             "%s/%d/telemetria", IB_TOPIC, MEU_ID);
    InteliBroker.subscribe(topicoTelemetria, aoReceberTelemetria);

    Serial.printf("[SETUP] Lendo RSSI a cada %d ms. Topico: %s\n",
                  IB_INTERVAL_MS, topicoTelemetria);
    ultimaPublicacao = millis();
}

void loop() {
    InteliBroker.loop(); // Linha obrigatória

    unsigned long agora = millis();

    // Apaga o LED depois da piscada
    if (LED_PIN >= 0 && ledDesligaEm && agora >= ledDesligaEm) {
        digitalWrite(LED_PIN, LOW);
        ledDesligaEm = 0;
    }

    // Detecta interrupção das publicações e mostra o motivo no Serial
    if (agora - ultimaPublicacao > ALERTA_SEM_DADOS && agora - ultimoAviso > REPETE_ALERTA) {
        ultimoAviso = agora;
        if (!semDados) {
            semDados = true;
            Serial.println("[INTERRUPCAO] Publicacoes pararam!");
        }
        Serial.printf("[INTERRUPCAO] %.0f s sem publicar | Wi-Fi: %s | RSSI atual: %ld dBm\n",
                      (agora - ultimaPublicacao) / 1000.0, estadoWifi(),
                      WiFi.status() == WL_CONNECTED ? (long)WiFi.RSSI() : 0L);
    }
}

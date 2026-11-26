// ╔════════════════════════════════════════════╗
// ║  NÃO ALTERAR — configurado pelo professor  ║
// ╚════════════════════════════════════════════╝
//
// Biblioteca de conexão ao broker MQTT do Inteli.
// Conecta automaticamente ao Wi-Fi e ao Mosquitto.
// API: begin(), loop(), send(), subscribe()
//
// Requer: PubSubClient by Nick O'Leary
// Instale em: Arduino IDE → Sketch → Include Library
//             → Manage Libraries → "PubSubClient"

#ifndef INTELI_BROKER_H
#define INTELI_BROKER_H

#include <WiFi.h>
#include <PubSubClient.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

// ── Credenciais da sala (não alterar) ──────────
#define IB_WIFI_SSID   "broker-c-iot"
#define IB_WIFI_PASS   "s0DOlgyKb7LYDPE4k4An"
#define IB_BROKER_IP   "192.168.10.2"
#define IB_BROKER_PORT 1883

// ── Parâmetros ─────────────────────────────────
#define IB_TOPIC       "inteli/iot"
#define IB_INTERVAL_MS 5000
#define IB_MAX_SUBS    4

// ================================================
class _InteliBroker {
public:

    // ── Inicializa Wi-Fi e MQTT ────────────────
    void begin(int deviceId) {
        Serial.begin(115200);
        _id  = deviceId;
        _seq = 0;
        _rc  = 0;
        snprintf(_pubTopic, sizeof(_pubTopic),
                 "%s/%d/telemetria", IB_TOPIC, _id);

        Serial.println();
        Serial.println("╔═══════════════════════════════════════╗");
        Serial.print(  "║  InteliBroker — ESP #");
        Serial.println(_id);
        Serial.println("╚═══════════════════════════════════════╝");

        _mqtt.setServer(IB_BROKER_IP, IB_BROKER_PORT);
        _mqtt.setBufferSize(512);
        _mqtt.setKeepAlive(60);
        _mqtt.setSocketTimeout(10);
        _connectWifi();
        _connectMqtt();
    }

    // ── Mantém conexão e envia telemetria ──────
    void loop() {
        unsigned long now = millis();

        // --- reconexão Wi-Fi ---
        if (WiFi.status() != WL_CONNECTED) {
            if (!_wifiConnecting) {
                Serial.println("[WiFi] Conexão perdida, reconectando...");
                WiFi.disconnect(true);
                WiFi.mode(WIFI_STA);
                WiFi.begin(IB_WIFI_SSID, IB_WIFI_PASS);
                _wifiConnecting = true;
                _wifiStartMs    = now;
            }
            if (now - _wifiStartMs > 20000) {
                Serial.println("[WiFi] FALHA: não reconectou em 20s, reiniciando ESP...");
                ESP.restart();
            }
            return;
        }
        if (_wifiConnecting) {
            _wifiConnecting = false;
            _rc++;
            Serial.print("[WiFi] Reconectado! IP: ");
            Serial.println(WiFi.localIP());
        }

        // --- reconexão MQTT ---
        if (!_mqtt.connected()) {
            if (now - _mqttRetryMs >= 2000) {
                _mqttRetryMs = now;
                Serial.println("[MQTT] Desconectado, tentando reconectar...");
                char cid[24];
                snprintf(cid, sizeof(cid), "esp-%d", _id);
                if (_mqtt.connect(cid)) {
                    Serial.println("[MQTT] Reconectado ao broker!");
                    _resubscribe();
                }
            }
            return;
        }
        _mqtt.loop();

        // --- publicação periódica ---
        if (now - _lastPub >= IB_INTERVAL_MS) _publish();
    }

    // ── Envia um dado junto com a telemetria ───
    void send(String key, float value) {
        _extra += ",\"" + key + "\":" + String(value, 2);
    }
    void send(String key, int value) {
        _extra += ",\"" + key + "\":" + String(value);
    }
    void send(String key, String value) {
        _extra += ",\"" + key + "\":\"" + value + "\"";
    }

    // ── Inscreve num tópico com callback ───────
    //    Exemplo:
    //    InteliBroker.subscribe("inteli/iot/1/comando",
    //        [](String topico, String msg) {
    //            Serial.println("Recebi: " + msg);
    //        });
    void subscribe(const char* topic,
                   void (*cb)(String topico, String mensagem)) {
        _addSub(topic, cb);
        _mqtt.setCallback(_dispatch);
        if (_mqtt.connected()) _mqtt.subscribe(topic);
    }

// ================================================
private:
    WiFiClient    _wifiClient;
    PubSubClient  _mqtt{_wifiClient};
    int           _id = 0;
    unsigned long _seq = 0, _rc = 0, _lastPub = 0;
    unsigned long _wifiStartMs = 0, _mqttRetryMs = 0;
    bool          _wifiConnecting = false;
    char          _pubTopic[64];
    String        _extra = "";

    // ── Tabela de inscrições ───────────────────
    struct _Sub {
        char topic[64];
        void (*cb)(String, String);
    };
    static _Sub _subs[IB_MAX_SUBS];
    static int  _subCount;

    // ── Wildcard matching (+ e #) ──────────────
    static bool _matchTopic(const char* pat, const char* top) {
        while (*pat && *top) {
            if (*pat == '#') return true;
            if (*pat == '+') {
                while (*top && *top != '/') top++;
                while (*pat && *pat != '/') pat++;
            } else {
                if (*pat != *top) return false;
                pat++; top++;
            }
        }
        if (*pat == '#') return true;
        return (*pat == '\0' && *top == '\0');
    }

    // ── Callback central do PubSubClient ───────
    static void _dispatch(char* topic, byte* payload,
                          unsigned int len) {
        String msg;
        msg.reserve(len);
        for (unsigned int i = 0; i < len; i++)
            msg += (char)payload[i];
        for (int i = 0; i < _subCount; i++) {
            if (_matchTopic(_subs[i].topic, topic)) {
                _subs[i].cb(String(topic), msg);
                return;
            }
        }
    }

    // ── Registra inscrição (sem duplicar) ──────
    void _addSub(const char* topic,
                 void (*cb)(String, String)) {
        for (int i = 0; i < _subCount; i++) {
            if (strcmp(_subs[i].topic, topic) == 0) {
                _subs[i].cb = cb;   // atualiza callback
                return;
            }
        }
        if (_subCount < IB_MAX_SUBS) {
            strncpy(_subs[_subCount].topic, topic, 63);
            _subs[_subCount].topic[63] = '\0';
            _subs[_subCount].cb = cb;
            _subCount++;
        }
    }

    // ── Reinscreve após reconexão ──────────────
    void _resubscribe() {
        for (int i = 0; i < _subCount; i++)
            _mqtt.subscribe(_subs[i].topic);
    }

    // ── Publicação periódica de telemetria ─────
    void _publish() {
        _lastPub = millis();
        if (!_mqtt.connected()) return;
        _seq++;
        char buf[256];
        snprintf(buf, sizeof(buf),
            "{\"device\":%d,\"seq\":%lu,\"rssi\":%ld,"
            "\"uptime_ms\":%lu,\"reconnects\":%lu%s}",
            _id, _seq, (long)WiFi.RSSI(),
            millis(), _rc, _extra.c_str());
        _mqtt.publish(_pubTopic, buf);
        _extra = "";
    }

    // ── Conexão inicial Wi-Fi (bloqueante) ─────
    void _connectWifi() {
        Serial.print("[WiFi] Conectando à rede \"");
        Serial.print(IB_WIFI_SSID);
        Serial.print("\"");
        WiFi.disconnect(true);
        WiFi.mode(WIFI_STA);
        WiFi.begin(IB_WIFI_SSID, IB_WIFI_PASS);
        unsigned long t = millis();
        while (WiFi.status() != WL_CONNECTED) {
            if (millis() - t > 30000) {
                Serial.println();
                Serial.println("[WiFi] FALHA: não conectou em 30s, reiniciando ESP...");
                ESP.restart();
            }
            Serial.print(".");
            vTaskDelay(500 / portTICK_PERIOD_MS);
        }
        _rc++;
        Serial.println();
        Serial.print("[WiFi] Conectado! IP: ");
        Serial.println(WiFi.localIP());
    }

    // ── Conexão inicial MQTT (bloqueante) ──────
    void _connectMqtt() {
        Serial.print("[MQTT] Conectando ao broker");
        char cid[24];
        snprintf(cid, sizeof(cid), "esp-%d", _id);
        unsigned long t = millis(), last = 0;
        while (!_mqtt.connected()) {
            if (millis() - t > 10000) {
                Serial.println();
                Serial.println("[MQTT] FALHA: não conectou em 10s, reiniciando ESP...");
                ESP.restart();
            }
            if (millis() - last >= 500) {
                last = millis();
                Serial.print(".");
                if (_mqtt.connect(cid)) {
                    _resubscribe();
                    Serial.println();
                    Serial.println("[MQTT] Conectado ao broker!");
                    return;
                }
            }
            vTaskDelay(100 / portTICK_PERIOD_MS);
        }
    }
};

// Inicialização dos membros estáticos
_InteliBroker::_Sub _InteliBroker::_subs[IB_MAX_SUBS];
int _InteliBroker::_subCount = 0;

// Instância global — use InteliBroker.begin(), .loop(), etc.
_InteliBroker InteliBroker;

#endif

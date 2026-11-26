# Ponderada: RSSI com ESP32 + MQTT

Mede a intensidade do sinal Wi-Fi (RSSI, em dBm) de um ESP32 em diferentes condições (blindagem metálica, mãos sobre a antena, orientação e distância) e mostra os dados ao vivo em um dashboard no navegador.

## Vídeo

🎥 **Link do vídeo:** https://drive.google.com/file/d/1dzGjgKs9aMkDZgNURlLsMS1TnoW8ZLix/view?usp=sharing

## Estrutura

```
esp32_rssi/
  esp32_rssi.ino       ← sketch do ESP32 (abra este na Arduino IDE)
  inteli_broker.h      ← biblioteca do professor, sem alterações
dashboard.py           ← ponte MQTT → navegador + gravação em CSV
dashboard.html         ← página do dashboard (servida pelo dashboard.py)
rssi_esp94_*.csv       ← dados gravados nas sessões de medição
```

## Como tudo funciona

```
ESP32 ──(Wi-Fi broker-c-iot)──► Broker Mosquitto 192.168.10.2:1883
  ▲                                   │
  └──── devolve a própria mensagem ───┤
                                      ▼
                           dashboard.py (notebook)
                                      │  Server-Sent Events
                                      ▼
                         navegador → http://localhost:8080
```

1. A biblioteca `inteli_broker.h` conecta o ESP32 ao Wi-Fi e ao broker. A cada 5 s ela lê `WiFi.RSSI()` e publica em `inteli/iot/<ID>/telemetria` um JSON como:
   ```json
   {"device":94,"seq":12,"rssi":-58,"uptime_ms":61000,"reconnects":1}
   ```
2. O sketch assina o **próprio** tópico de telemetria. Quando o broker devolve a mensagem, ele imprime o valor no Monitor Serial. Isso prova que o broker recebeu a amostra, e o número no Serial é o mesmo que chega ao dashboard.
3. O `dashboard.py` roda no notebook, assina o mesmo tópico e repassa cada amostra ao navegador em tempo real. O navegador não fala MQTT pela porta 1883 (TCP puro), por isso o script faz a ponte.
4. O dashboard marca cada amostra com a condição de teste selecionada no momento e calcula as estatísticas de cada uma.

## 1. Sketch do ESP32 (`esp32_rssi.ino`)

### O que ele faz

- **`setup()`**: chama `InteliBroker.begin(94)`, monta o tópico `inteli/iot/94/telemetria` e se inscreve nele com a função `aoReceberTelemetria`.
- **`aoReceberTelemetria()`**: extrai `rssi`, `seq` e `reconnects` do JSON (função `lerCampo`), classifica o sinal e imprime uma linha no Serial. Também pisca o LED azul da placa (GPIO 2) a cada amostra confirmada.
- **`loop()`**: mantém a conexão (`InteliBroker.loop()`) e vigia as publicações. Se passar **12 s** sem amostra, imprime `[INTERRUPCAO]` com o estado do Wi-Fi e o RSSI atual, repetindo a cada 5 s. Quando as amostras voltam, imprime `[RETOMADA]` com o tempo que ficou sem dados.

Classificação usada em `qualidade()`:

| RSSI (dBm) | Qualidade |
|---|---|
| ≥ -55 | excelente |
| -56 a -67 | bom |
| -68 a -75 | razoável |
| -76 a -85 | fraco |
| < -85 | muito fraco |

Ajustes no topo do arquivo: `MEU_ID`, `LED_PIN` (-1 desliga o LED), `ALERTA_SEM_DADOS` e `REPETE_ALERTA`.

### Como rodar

1. Instale a biblioteca **PubSubClient** (Nick O'Leary) na Arduino IDE.
2. Abra `esp32_rssi/esp32_rssi.ino`. O `inteli_broker.h` precisa estar na mesma pasta.
3. Se o seu ID não for 94, troque o número em `InteliBroker.begin(94)` **e** em `#define MEU_ID 94`.
4. Grave na placa e abra o Monitor Serial em **115200 baud**.

Saída esperada:

```
[SETUP] Lendo RSSI a cada 5000 ms. Topico: inteli/iot/94/telemetria
[RSSI] amostra #12    -58 dBm  (bom)  t=61.3 s  -> publicado em inteli/iot/94/telemetria
[INTERRUPCAO] Publicacoes pararam!
[INTERRUPCAO] 15 s sem publicar | Wi-Fi: conexao perdida | RSSI atual: 0 dBm
[RETOMADA] Publicacoes voltaram apos 21.4 s sem dados
[INFO] Wi-Fi foi reconectado (total de conexoes: 2)
```

A biblioteca também mostra `[WiFi]` e `[MQTT]` quando reconecta. Se o Wi-Fi não voltar em 20 s, o ESP reinicia sozinho.

## 2. Dashboard (`dashboard.py` + `dashboard.html`)

### O que o script faz

- **Ponte MQTT**: conecta ao broker com `paho-mqtt` (funciona com as versões 1.x e 2.x), assina `<prefixo>/<device>/telemetria` e reconecta sozinho a cada 1–5 s se a conexão cair.
- **Diagnóstico de rede**: antes de conectar, mostra o IP do notebook e testa se a porta do broker está acessível. Se falhar, sugere as causas mais comuns (rede errada, VPN/firewall, IP errado).
- **Servidor HTTP** (porta 8080, só biblioteca padrão do Python):
  - `GET /` → entrega o `dashboard.html`;
  - `GET /events` → fluxo Server-Sent Events. Quem abre a página recebe primeiro o histórico da sessão (até 20.000 eventos) e depois cada amostra nova, ao vivo;
  - `POST /condition` → define a condição de teste atual. As próximas amostras ficam marcadas com ela.
- **Eventos enviados**: `sample` (amostra), `condition` (troca de condição) e `broker` (conectado/desconectado), todos com timestamp.
- **Gravação em CSV**: cada amostra é salva em `rssi_esp<ID>_<data>_<hora>.csv`, na mesma pasta do script, com as colunas:
  `timestamp_ms, hora, device, seq, rssi_dbm, reconnects, uptime_ms, condicao`
- **Modo demo** (`--demo`): gera dados falsos com o desvio típico de cada condição (ex.: -28 dB dentro do metal, -9 dB com as mãos), incluindo quedas de ~15 s dentro do recipiente. Serve para testar o dashboard sem o ESP.

### O que a página mostra

- Gráfico do RSSI ao longo do tempo, com uma faixa colorida para cada condição;
- Interrupções como faixa vermelha hachurada e o aviso "INTERRUPÇÃO / RETOMADA" na lista de eventos;
- Tabela de comparações com n, média, mínimo, máximo e o Δ (diferença de médias) de cada par de condições:

| Teste | Condições |
|---|---|
| Blindagem | Fora (antes) → Dentro → Fora (depois) |
| Mãos | Descoberta → Coberta c/ mãos |
| Orientação | Vertical → Horizontal |
| Distância | Perto → Longe |

### Como rodar

O notebook precisa estar na rede Wi-Fi **`broker-c-iot`**.

```bash
pip install paho-mqtt
python dashboard.py --device 94
```

Abra **http://localhost:8080**. Não precisa de internet.

| Opção | Padrão | Para quê |
|---|---|---|
| `--device` | 94 | ID do ESP32 |
| `--broker` | 192.168.10.2 | IP do broker |
| `--port` | 1883 | porta MQTT |
| `--prefix` | inteli/iot | prefixo do tópico (`casa/iot` em casa) |
| `--interval` | 5000 | intervalo de publicação do ESP (ms) |
| `--http` | 8080 | porta da página web |
| `--demo` | — | gera dados falsos para testar |

Exemplos:

- Testar sem o ESP: `python dashboard.py --demo`
- Broker de casa (Docker): `python dashboard.py --device 94 --broker localhost --prefix casa/iot`

**Como usar:** clique na condição **antes** de mudar a montagem. As amostras seguintes ficam marcadas com ela. Mude só o fator que está sendo testado: mesma altura, mesma posição da placa e pessoas paradas durante cada medição.

## 3. Resultados esperados

- **Metal**: atenua bastante, às vezes a ponto de derrubar a conexão (gaiola de Faraday).
- **Mãos**: atenuam alguns dB, porque o corpo absorve 2,4 GHz.
- **Orientação**: muda a polarização da antena em relação à do roteador.
- **Distância**: longe dá RSSI menor por causa da perda no espaço livre e dos obstáculos.

Os dados medidos estão em `rssi_esp94_20261126_110042.csv`.

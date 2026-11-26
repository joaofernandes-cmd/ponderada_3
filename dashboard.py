#!/usr/bin/env python3
"""
Dashboard de RSSI — ponte MQTT -> navegador.

O navegador não fala MQTT pela porta 1883 (TCP puro). Este script se
conecta ao broker, assina a telemetria do seu ESP32 e entrega cada
amostra para a página dashboard.html em tempo real (Server-Sent Events).
Não precisa de internet: só do Wi-Fi da sala.

Instalação (uma vez):   pip install paho-mqtt
Na sala:                python dashboard.py --device 94
Em casa (Docker):       python dashboard.py --device 94 --broker localhost --prefix casa/iot
Testar sem ESP:         python dashboard.py --demo
Depois abra:            http://localhost:8080
"""

import argparse
import csv
import json
import math
import queue
import random
import threading
import time
from collections import deque
from datetime import datetime
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

HERE = Path(__file__).resolve().parent

# ── Estado compartilhado ──────────────────────────────────────────────
lock = threading.Lock()
clients: set[queue.Queue] = set()
history: deque = deque(maxlen=20000)   # eventos para quem abrir a página depois
state = {"broker": "desconectado", "cond": None}
args = None
csv_path = None


def now_ms() -> int:
    return int(time.time() * 1000)


def broadcast(event: dict, keep: bool = True) -> None:
    with lock:
        if keep:
            history.append(event)
        for q in list(clients):
            try:
                q.put_nowait(event)
            except queue.Full:
                pass


def log_csv(ts: int, data: dict, cond) -> None:
    new = not csv_path.exists()
    with csv_path.open("a", newline="", encoding="utf-8") as f:
        w = csv.writer(f)
        if new:
            w.writerow(["timestamp_ms", "hora", "device", "seq", "rssi_dbm",
                        "reconnects", "uptime_ms", "condicao"])
        w.writerow([ts, datetime.fromtimestamp(ts / 1000).strftime("%H:%M:%S"),
                    data.get("device"), data.get("seq"), data.get("rssi"),
                    data.get("reconnects"), data.get("uptime_ms"), cond or ""])


def on_sample(data: dict) -> None:
    ts = now_ms()
    cond = state["cond"]
    broadcast({"type": "sample", "ts": ts, "data": data, "cond": cond})
    log_csv(ts, data, cond)
    print(f"[{datetime.now():%H:%M:%S}] seq={data.get('seq')} rssi={data.get('rssi')} dBm"
          f"  cond={cond or '-'}")


def set_broker(s: str) -> None:
    if state["broker"] != s:
        state["broker"] = s
        broadcast({"type": "broker", "ts": now_ms(), "state": s})
        print(f"[MQTT] broker {s}")


# ── MQTT ──────────────────────────────────────────────────────────────
def diagnose_network() -> None:
    """Testa se o notebook alcança o broker antes de tentar o MQTT."""
    import socket
    print("\n[DIAG] Verificando rede...")
    try:
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        s.connect((args.broker, args.port))
        meu_ip = s.getsockname()[0]
        s.close()
        print(f"[DIAG] IP deste notebook: {meu_ip}")
        if args.broker.startswith("192.168.10.") and not meu_ip.startswith("192.168.10."):
            print("[DIAG] ATENÇÃO: o broker está em 192.168.10.x mas este notebook não.")
            print("[DIAG]   → Conecte o notebook na rede Wi-Fi 'broker-c-iot' (a mesma do ESP).")
    except OSError as e:
        print(f"[DIAG] Não consegui descobrir o IP local: {e}")
    try:
        with socket.create_connection((args.broker, args.port), timeout=3):
            print(f"[DIAG] OK: porta {args.port} de {args.broker} está acessível.\n")
    except OSError as e:
        print(f"[DIAG] FALHA: não consegui abrir {args.broker}:{args.port} ({e}).")
        print("[DIAG]   Possíveis causas:")
        print("[DIAG]   1. Notebook em outra rede (precisa estar no Wi-Fi 'broker-c-iot').")
        print("[DIAG]   2. VPN, proxy ou firewall bloqueando (desative a VPN e tente de novo).")
        print("[DIAG]   3. IP do broker errado (use --broker <ip>).")
        print("[DIAG]   O script continua tentando a cada poucos segundos.\n")


def start_mqtt(topic: str) -> None:
    import paho.mqtt.client as mqtt

    cid = f"dashboard-{args.device}-{random.randint(1000, 9999)}"
    try:  # paho-mqtt 2.x
        client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id=cid)
    except AttributeError:  # paho-mqtt 1.x
        client = mqtt.Client(client_id=cid)

    def _rc_ok(rc) -> bool:
        # paho 2.x: ReasonCode (is_failure); paho 1.x: int (0 = ok)
        if hasattr(rc, "is_failure"):
            return not rc.is_failure
        return rc == 0

    def on_connect(c, userdata, flags, rc, *a):
        if _rc_ok(rc):
            set_broker("conectado")
            c.subscribe(topic)
            print(f"[MQTT] assinando {topic}")
        else:
            set_broker(f"recusado ({rc})")
            print(f"[MQTT] broker recusou a conexão: {rc}")

    def on_disconnect(c, *a):
        set_broker("desconectado")

    def on_connect_fail(c, *a):
        set_broker("sem rota até o broker")
        print(f"[MQTT] não alcancei {args.broker}:{args.port} — tentando de novo...")

    def on_message(c, userdata, msg):
        try:
            on_sample(json.loads(msg.payload.decode("utf-8", "replace")))
        except json.JSONDecodeError:
            print("[MQTT] mensagem não-JSON ignorada:", msg.payload[:80])

    client.on_connect = on_connect
    client.on_disconnect = on_disconnect
    client.on_message = on_message
    try:
        client.on_connect_fail = on_connect_fail
    except AttributeError:
        pass
    client.reconnect_delay_set(1, 5)
    diagnose_network()
    print(f"[MQTT] conectando em {args.broker}:{args.port} ...")
    client.connect_async(args.broker, args.port, keepalive=30)
    client.loop_start()


# ── Modo demonstração (sem ESP) ───────────────────────────────────────
DEMO_OFFSET = {"fora": 0, "dentro": -28, "depois": 0, "descoberta": 0, "maos": -9,
               "vertical": 0, "horizontal": -5, "perto": 12, "longe": -14}


def start_demo() -> None:
    def run():
        set_broker("conectado (demo)")
        seq, rc, boot = 0, 1, time.time()
        while True:
            time.sleep(args.interval / 1000)
            cond = state["cond"]
            # Dentro do recipiente às vezes a conexão cai por ~15 s
            if cond == "dentro" and random.random() < 0.15:
                time.sleep(15)
                rc += 1
            seq += 1
            base = -58 + 3 * math.sin(seq / 7)
            rssi = round(base + DEMO_OFFSET.get(cond, 0) + random.gauss(0, 1.5))
            on_sample({"device": args.device, "seq": seq, "rssi": rssi,
                       "uptime_ms": int((time.time() - boot) * 1000), "reconnects": rc})
    threading.Thread(target=run, daemon=True).start()


# ── HTTP ──────────────────────────────────────────────────────────────
class Handler(BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def _send(self, code, body: bytes, ctype="application/json"):
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        if self.path in ("/", "/index.html"):
            self._send(200, (HERE / "dashboard.html").read_bytes(), "text/html; charset=utf-8")
        elif self.path == "/events":
            self.stream()
        else:
            self._send(404, b"{}")

    def do_POST(self):
        if self.path == "/condition":
            n = int(self.headers.get("Content-Length", 0))
            cond = json.loads(self.rfile.read(n) or b"{}").get("cond")
            state["cond"] = cond
            broadcast({"type": "condition", "ts": now_ms(), "cond": cond})
            print(f"[COND] condição atual: {cond or '-'}")
            self._send(200, b'{"ok":true}')
        else:
            self._send(404, b"{}")

    def stream(self):
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream")
        self.send_header("Cache-Control", "no-cache")
        self.end_headers()
        q: queue.Queue = queue.Queue(maxsize=5000)
        with lock:
            init = {"type": "init", "ts": now_ms(), "history": list(history),
                    "broker": state["broker"], "cond": state["cond"],
                    "config": {"device": args.device, "interval": args.interval,
                               "topic": args.topic, "broker": f"{args.broker}:{args.port}",
                               "demo": args.demo}}
            clients.add(q)
        try:
            self.wfile.write(f"data: {json.dumps(init)}\n\n".encode())
            self.wfile.flush()
            while True:
                try:
                    ev = q.get(timeout=10)
                    self.wfile.write(f"data: {json.dumps(ev)}\n\n".encode())
                except queue.Empty:
                    self.wfile.write(b": ping\n\n")
                self.wfile.flush()
        except (BrokenPipeError, ConnectionResetError, OSError):
            pass
        finally:
            with lock:
                clients.discard(q)


def main():
    global args, csv_path
    p = argparse.ArgumentParser(description="Dashboard de RSSI via MQTT")
    p.add_argument("--device", type=int, default=94, help="ID do seu ESP32 (padrão 94)")
    p.add_argument("--broker", default="192.168.10.2", help="IP do broker (sala: 192.168.10.2)")
    p.add_argument("--port", type=int, default=1883)
    p.add_argument("--prefix", default="inteli/iot", help="sala: inteli/iot | casa: casa/iot")
    p.add_argument("--interval", type=int, default=5000, help="intervalo de publicação do ESP (ms)")
    p.add_argument("--http", type=int, default=8080, help="porta da página web")
    p.add_argument("--demo", action="store_true", help="gera dados falsos para testar")
    args = p.parse_args()
    args.topic = f"{args.prefix}/{args.device}/telemetria"
    csv_path = HERE / f"rssi_esp{args.device}_{datetime.now():%Y%m%d_%H%M%S}.csv"

    if args.demo:
        start_demo()
    else:
        start_mqtt(args.topic)

    srv = ThreadingHTTPServer(("0.0.0.0", args.http), Handler)
    srv.daemon_threads = True
    print(f"\n  Dashboard: http://localhost:{args.http}\n  CSV: {csv_path.name}\n")
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        print("\nEncerrado.")


if __name__ == "__main__":
    main()
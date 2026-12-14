# PS2 wired gamepad diagnostics for ESP32-C3 / Arduino C3_v11
# Runs on the Windows workstation; reads the same COM4 serial stream as the original sketch.
import json
import re
import threading
import time
from collections import deque
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

import serial

PORT = "COM4"
BAUD = 115200
HOST = "127.0.0.1"
HTTP_PORT = 8765
BUTTONS = ["SELECT", "L3", "R3", "START", "UP", "RIGHT", "DOWN", "LEFT",
           "L2", "R2", "L1", "R1", "TRIANGLE", "CIRCLE", "CROSS", "SQUARE"]
B_PATTERN = re.compile(r"(?:^|\s)(?:BTN|B)=([0-9A-Fa-f]{4})(?:\s|$)")
PAIR_PATTERN = re.compile(r"\b(GOOD|BAD|PS2|RF)=(\d+)")
J_PATTERN = re.compile(r"\bJ=(\d+),(\d+),(\d+),(\d+)")

_lock = threading.Lock()
_state = {
    "port": PORT, "serial": "Đang kết nối", "ps2": None,
    "raw": None, "pressed": [], "hits": {k: 0 for k in BUTTONS},
    "events": [], "good": None, "bad": None, "rf": None,
    "axes": None, "last_rx": 0, "last_button_event": 0,
}
_log = deque(maxlen=12)

def update_button(raw_value):
    timestamp = time.time()
    previous = _state["raw"]
    _state["raw"] = raw_value
    _state["last_rx"] = timestamp
    pressed = [name for bit, name in enumerate(BUTTONS) if not (raw_value & (1 << bit))]
    _state["pressed"] = pressed
    if previous is not None and previous != raw_value:
        newly_pressed = [BUTTONS[i] for i in range(16)
                         if (previous & (1 << i)) and not (raw_value & (1 << i))]
        newly_released = [BUTTONS[i] for i in range(16)
                          if not (previous & (1 << i)) and (raw_value & (1 << i))]
        for name in newly_pressed:
            _state["hits"][name] += 1
            _log.appendleft(time.strftime("%H:%M:%S") + "  NHẤN " + name)
        for name in newly_released:
            _log.appendleft(time.strftime("%H:%M:%S") + "  NHẢ  " + name)
        _state["last_button_event"] = timestamp
        _state["events"] = list(_log)

def process_line(line):
    if not line:
        return
    with _lock:
        _state["last_rx"] = time.time()
        for key, val in PAIR_PATTERN.findall(line):
            if key == "PS2":
                _state["ps2"] = int(val)
            elif key == "RF":
                _state["rf"] = int(val)
            elif key == "GOOD":
                _state["good"] = int(val)
            elif key == "BAD":
                _state["bad"] = int(val)
        match = J_PATTERN.search(line)
        if match:
            _state["axes"] = [int(x) for x in match.groups()]
        button = B_PATTERN.search(line)
        if button:
            update_button(int(button.group(1), 16))

def serial_loop():
    while True:
        try:
            with serial.Serial(PORT, BAUD, timeout=0.15) as dev:
                with _lock:
                    _state["serial"] = "Đã kết nối " + PORT
                    _state["raw"] = None
                    _state["pressed"] = []
                    _state["ps2"] = None
                print("SERIAL CONNECTED", PORT, flush=True)
                while True:
                    binary = dev.readline()
                    if binary:
                        process_line(binary.decode("utf-8", errors="replace").strip())
        except Exception as exc:
            with _lock:
                _state["serial"] = "Mất cổng: " + str(exc)
                _state["ps2"] = None
                _state["raw"] = None
                _state["pressed"] = []
            print("SERIAL ERROR", str(exc), flush=True)
            time.sleep(1.5)

HTML = r"""<!doctype html>
<html lang="vi"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>TLA PS2 Button Tester</title>
<style>
:root{color-scheme:dark;--bg:#080e1b;--panel:#111d30;--border:#293a52;--text:#edf5ff;--muted:#95a8c3;--active:#47eac8}
*{box-sizing:border-box}body{margin:0;background:radial-gradient(ellipse at top,#192d48 0%,var(--bg) 64%);
color:var(--text);font:15px "Segoe UI",system-ui,sans-serif;min-height:100vh}
main{max-width:1020px;margin:auto;padding:30px 20px 40px}
header{display:flex;justify-content:space-between;align-items:flex-start;gap:16px;flex-wrap:wrap}
.brand{font-weight:700;letter-spacing:.11em;color:var(--active);font-size:12px}
h1{font-size:clamp(25px,4vw,36px);margin:6px 0 2px}p{color:var(--muted);margin:8px 0 0}
.status{padding:10px 16px;border:1px solid var(--border);border-radius:999px;background:#15253a;color:#e5b86c;font-weight:650}
.status.ok{color:var(--active);border-color:#245d58}
.stats{display:flex;gap:10px;flex-wrap:wrap;margin:23px 0}
.stat{background:#122036;border:1px solid var(--border);border-radius:12px;padding:12px 16px;min-width:150px;flex:1}
.stat small{color:var(--muted);display:block}.stat strong{font-size:19px;font-variant-numeric:tabular-nums}
.section{color:#9fbad5;margin:19px 0 10px;font-size:12px;letter-spacing:.14em;font-weight:750}
.grid{display:grid;grid-template-columns:repeat(4,1fr);gap:12px}
.btn{border:1px solid var(--border);border-radius:14px;background:linear-gradient(135deg,#1a293e,#112034);
padding:17px 14px;min-height:83px;display:flex;align-items:center;justify-content:space-between;gap:12px;
transition:background .07s,border-color .07s,box-shadow .07s}
.btn .name{font-size:17px;font-weight:800;letter-spacing:.04em}
.btn .count{font-size:12px;color:#869cb5;text-align:right}.btn .count b{display:block;color:#c8d5e7;font-size:18px}
.btn.active{background:linear-gradient(135deg,#0d776c,#1c4e53);border-color:#53f5d1;
box-shadow:0 0 0 1px #2a927e,0 0 24px #1d9d8050}
.btn.active .name,.btn.active .count,.btn.active .count b{color:white}
.btn.trigger{min-height:115px}.btn.trigger .name{font-size:27px}
.layout{display:grid;grid-template-columns:1fr 1fr;gap:16px}
.panel{border:1px solid var(--border);background:#0d192a88;padding:14px;border-radius:16px}
.panel .grid{grid-template-columns:repeat(2,1fr)}
.events{margin-top:20px;border:1px solid var(--border);border-radius:14px;background:#0c1829;padding:16px}
.events h2{font-size:15px;margin:0 0 10px}.events .log{font-family:Consolas,monospace;color:#cdd9ed;line-height:1.85;min-height:38px}
.note{font-size:13px;line-height:1.6;color:var(--muted);margin-top:18px}
@media(max-width:680px){main{padding:20px 12px}.grid{grid-template-columns:repeat(2,1fr)}
.layout{grid-template-columns:1fr}.btn{padding:14px 12px}.stat{min-width:100px}}
</style></head>
<body><main>
<header><div><div class="brand">TÙNG LÂM AUTOMATION · ESP32-C3 / COM4</div>
<h1>PS2 Button Tester</h1>
<p>Nhấn nút trên tay cầm. Nút được ESP32 đọc sẽ sáng màu xanh ngay lập tức.</p></div>
<div id="conn" class="status">● Đang kết nối COM4</div></header>
<div class="stats">
<div class="stat"><small>PS2 DATA</small><strong id="ps2">—</strong></div>
<div class="stat"><small>RAW BUTTONS</small><strong id="hex">—</strong></div>
<div class="stat"><small>GOOD / BAD</small><strong id="frames">—</strong></div>
<div class="stat"><small>ĐỘ TRỄ NHẬN</small><strong id="age">—</strong></div>
</div>
<div class="section">TRIGGER · KIỂM TRA L2 / R2</div>
<div class="grid" id="triggers"></div>
<div class="section">NÚT VAI VÀ THAO TÁC</div>
<div class="grid" id="shoulders"></div>
<div class="layout"><section><div class="section">D-PAD</div><div class="panel"><div class="grid" id="dpad"></div></div></section>
<section><div class="section">NÚT MẶT</div><div class="panel"><div class="grid" id="face"></div></div></section></div>
<div class="section">NÚT HỆ THỐNG & JOYSTICK</div><div class="grid" id="special"></div>
<div class="events"><h2>Nhật ký nhấn / nhả mới nhất</h2><div class="log" id="events">Chưa có nút được nhấn.</div></div>
<p class="note">Đèn xanh = bit PS2 được đọc là đang nhấn. Số lần nhấn được đếm từ lúc mở bộ giám sát.
Dữ liệu nhận trực tiếp qua USB COM4, không qua Bluetooth hoặc nRF24.
Nếu giao tiếp PS2 báo OK nhưng L2/R2 không sáng trong khi các nút khác sáng, tín hiệu L2/R2 chưa đến được dữ liệu của ESP32.
Bản thử nghiệm này không tự kết luận tay cầm hỏng.</p>
</main>
<script>
const groups={triggers:["L2","R2"],shoulders:["L1","R1"],dpad:["UP","LEFT","RIGHT","DOWN"],
face:["TRIANGLE","CIRCLE","CROSS","SQUARE"],special:["SELECT","START","L3","R3"]};
const cards={};
for(const [id,names] of Object.entries(groups)){const g=document.getElementById(id);
for(const name of names){const el=document.createElement("div");el.className="btn"+(id==="triggers"?" trigger":"");
el.innerHTML='<span class="name">'+name+'</span><span class="count">SỐ LẦN<b>0</b></span>';
el.dataset.name=name;g.appendChild(el);cards[name]=el;}}
let busy=false;
async function update(){if(busy)return;busy=true;
try{const response=await fetch("/api/status",{cache:"no-store"});if(!response.ok)throw Error("HTTP "+response.status);
const s=await response.json();const fresh=s.age_ms!==null&&s.age_ms<2000;
const good=fresh&&s.ps2===1;const c=document.getElementById("conn");
c.className="status"+(good?" ok":"");c.textContent=good?"● PS2 ĐANG HOẠT ĐỘNG":"● "+(s.serial||"Không có COM4");
document.getElementById("ps2").textContent=good?"OK":"CHƯA CÓ DỮ LIỆU";
document.getElementById("hex").textContent=fresh&&s.raw!==null?"0x"+s.raw.toString(16).toUpperCase().padStart(4,"0"):"—";
document.getElementById("frames").textContent=s.good===null?"—":String(s.good)+" / "+String(s.bad);
document.getElementById("age").textContent=s.age_ms===null?"—":String(s.age_ms)+" ms";
for(const [name,el] of Object.entries(cards)){el.classList.toggle("active",good&&s.pressed.includes(name));
el.querySelector("b").textContent=String(s.hits[name]||0);}
const logs=s.events||[];const block=document.getElementById("events");block.textContent=logs.length?logs.join("\n"):"Chưa có sự kiện nhấn / nhả.";
block.style.whiteSpace="pre-line";
}catch(error){document.getElementById("conn").textContent="● Không kết nối được ứng dụng giám sát";}
finally{busy=false;}}
setInterval(update,120);update();
</script></body></html>"""

class Handler(BaseHTTPRequestHandler):
    def do_GET(self):
        if self.path == "/" or self.path.startswith("/index"):
            payload = HTML.encode("utf-8")
            mime = "text/html; charset=utf-8"
        elif self.path.startswith("/api/status"):
            with _lock:
                snapshot = dict(_state)
                snapshot["hits"] = dict(_state["hits"])
                snapshot["events"] = list(_state["events"])
                snapshot["pressed"] = list(_state["pressed"])
            now = time.time()
            snapshot["age_ms"] = (round((now - snapshot["last_rx"]) * 1000)
                                  if snapshot["last_rx"] else None)
            payload = json.dumps(snapshot, ensure_ascii=False).encode("utf-8")
            mime = "application/json; charset=utf-8"
        else:
            self.send_error(404)
            return
        self.send_response(200)
        self.send_header("Content-Type", mime)
        self.send_header("Cache-Control", "no-store")
        self.send_header("Content-Length", str(len(payload)))
        self.end_headers()
        self.wfile.write(payload)
    def log_message(self, *args):
        pass

if __name__ == "__main__":
    threading.Thread(target=serial_loop, name="COM4 reader", daemon=True).start()
    print("PS2 LIVE GUI http://127.0.0.1:8765", flush=True)
    ThreadingHTTPServer((HOST, HTTP_PORT), Handler).serve_forever()

#!/usr/bin/env python3
"""ESP-12F HomeKit 多路温度监测站 - 本地 Web 控制台与 3.2 寸屏幕预览仿真工具（零第三方依赖）。

用法:
    python tools/web_preview.py
    python tools/web_preview.py --port 8080 --no-browser
"""

import argparse
import html
import math
import random
import struct
import threading
import time
import webbrowser
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, urlparse


class SimState:
    """维护与固件一致的仿真设备状态与历史曲线数据。"""

    def __init__(self) -> None:
        self.lock = threading.Lock()
        self.start_time = time.time()
        self.sample_interval_ms = 3000
        self.report_interval_ms = 5000
        self.history_interval_ms = 120000
        self.screen_theme = 0  # 0=明亮白昼, 1=荧光深色
        self.screen_rotation = 1  # 0=竖正, 1=横正, 2=竖反180, 3=横反180
        self.screen_grid_order = 0  # 0=按列(A1/A5,A2/A6...), 1=按行(A1/A2,A3/A4...)
        self.sensors = [
            {"pin": 12, "slot": 1, "rom": "28:FF:64:1E:00:00:01:A1", "base": 24.5, "offset": 0.0, "min1": 10.0, "max1": 30.0, "min2": 0.0, "max2": 40.0},
            {"pin": 12, "slot": 2, "rom": "28:FF:64:1E:00:00:02:B2", "base": 31.8, "offset": -0.3, "min1": 10.0, "max1": 30.0, "min2": 0.0, "max2": 40.0},
            {"pin": 12, "slot": 3, "rom": "28:FF:64:1E:00:00:03:C3", "base": 42.3, "offset": 0.2, "min1": 10.0, "max1": 30.0, "min2": 0.0, "max2": 40.0},
            {"pin": 13, "slot": 4, "rom": "28:FF:64:1E:00:00:04:D4", "base": 22.1, "offset": 0.0, "min1": 10.0, "max1": 30.0, "min2": 0.0, "max2": 40.0},
            {"pin": 13, "slot": 5, "rom": "28:FF:64:1E:00:00:05:E5", "base": 26.4, "offset": 0.5, "min1": 10.0, "max1": 30.0, "min2": 0.0, "max2": 40.0},
            {"pin": 13, "slot": 6, "rom": "28:FF:64:1E:00:00:06:F6", "base": 18.7, "offset": -0.1, "min1": 10.0, "max1": 30.0, "min2": 0.0, "max2": 40.0},
        ]
        self.history: list[tuple[int, list[int]]] = []
        self._seed_history()

    def _seed_history(self) -> None:
        """生成过去 24 小时每分钟一条的模拟二进制历史曲线记录。"""
        now = int(time.time())
        total = 24 * 60
        rng = random.Random(42)
        self.history.clear()
        for step in range(total, -1, -1):
            ts = now - step * 60
            temps = [-32768] * 8
            for idx, s in enumerate(self.sensors):
                slot_idx = s["slot"] - 1
                wave = math.sin((total - step) / 45.0 + idx * 0.9) * 3.2
                noise = rng.uniform(-0.2, 0.2)
                val = s["base"] + wave + noise + s["offset"]
                temps[slot_idx] = int(round(val * 10))
            self.history.append((ts, temps))

    def live_sensors(self) -> list[dict]:
        """返回按槽位升序排列的实时探头读数快照。"""
        elapsed = time.time() - self.start_time
        ordered = sorted(self.sensors, key=lambda x: x["slot"])
        result = []
        for idx, s in enumerate(ordered):
            raw = s["base"] + math.sin(elapsed / 8.0 + idx * 1.1) * 0.6
            curr = raw + s["offset"]
            level = 0
            if curr < s["min2"] or curr > s["max2"]:
                level = 2
            elif curr < s["min1"] or curr > s["max1"]:
                level = 1
            result.append({**s, "raw": raw, "curr": curr, "level": level, "name": f"A{s['slot']} 温度 (IO{s['pin']})"})
        return result


STATE = SimState()


def format_uptime(seconds: int) -> str:
    days, rem = divmod(seconds, 86400)
    hours, rem = divmod(rem, 3600)
    minutes, secs = divmod(rem, 60)
    if days > 0:
        return f"{days}天 {hours:02d}小时 {minutes:02d}分 {secs:02d}秒"
    if hours > 0:
        return f"{hours}小时 {minutes:02d}分 {secs:02d}秒"
    return f"{minutes}分 {secs:02d}秒"


def render_tft_preview(sensors: list[dict], theme: int, rotation: int, grid_order: int) -> str:
    """生成与 3.2 寸 ST7789 物理屏幕一致的 HTML/CSS 虚拟预览框。"""
    portrait = rotation in (0, 2)
    w, h = (240, 320) if portrait else (320, 240)
    bg = "#000000" if theme == 1 else "#ffffff"
    grid = "#8410" if theme == 1 else "#d1d5db"
    idx_col = "#67e8f9" if theme == 1 else "#0284c7"
    c_norm = "#4ade80" if theme == 1 else "#15803d"
    c_warn = "#fbbf24" if theme == 1 else "#ea580c"
    c_err = "#f87171" if theme == 1 else "#dc2626"
    c_off = "#6b7280" if theme == 1 else "#cbd5e1"

    slot_map = {s["slot"]: s for s in sensors}
    slot_seq = [1, 2, 3, 4, 5, 6, 7, 8] if grid_order == 1 else [1, 5, 2, 6, 3, 7, 4, 8]
    cells = []
    for slot in slot_seq:
        s = slot_map.get(slot)
        if s:
            col = c_err if s["level"] == 2 else (c_warn if s["level"] == 1 else c_norm)
            val_txt = f"{s['curr']:.1f}°C"
        else:
            col = c_off
            val_txt = "--.-°C"
        cells.append(
            f"<div style='border:1px solid {grid};padding:4px 6px;display:flex;flex-direction:column;justify-content:space-between;'>"
            f"<div style='font-size:11px;font-weight:bold;color:{idx_col};text-align:left;'>A{slot}</div>"
            f"<div style='font-size:{18 if portrait else 20}px;font-weight:bold;color:{col};text-align:center;font-family:sans-serif;'>{val_txt}</div>"
            f"</div>"
        )

    rot_names = {0: "纵向-正向", 1: "横向-正向", 2: "纵向-反向180°", 3: "横向-反向180°"}
    return (
        f"<div style='background:#eef2f7;border:1.5px dashed #64748b;border-radius:10px;padding:12px;margin:12px 0;text-align:center;'>"
        f"<div style='font-size:13px;font-weight:bold;color:#334155;margin-bottom:8px;'>🖥️ 3.2寸 ST7789 虚拟屏幕预览 ({w}×{h} · {rot_names.get(rotation, '')})</div>"
        f"<div style='width:{w}px;height:{h}px;margin:0 auto;background:{bg};border:3px solid #1e293b;border-radius:6px;overflow:hidden;display:flex;flex-direction:column;box-shadow:0 4px 14px rgba(0,0,0,0.2);'>"
        f"<div style='background:#0284c7;color:#fff;font-size:10px;padding:4px 8px;display:flex;justify-content:space-between;font-family:monospace;'>"
        f"<span>IP: 127.0.0.1</span><span>Sensors: {len(sensors)}</span></div>"
        f"<div style='flex:1;display:grid;grid-template-columns:1fr 1fr;grid-template-rows:repeat(4,1fr);'>{''.join(cells)}</div>"
        f"</div></div>"
    )


def render_home_html() -> str:
    with STATE.lock:
        sensors = STATE.live_sensors()
        theme = STATE.screen_theme
        rotation = STATE.screen_rotation
        grid_order = STATE.screen_grid_order
        sample_ms = STATE.sample_interval_ms
        report_ms = STATE.report_interval_ms
        hist_ms = STATE.history_interval_ms
        up_sec = int(time.time() - STATE.start_time)

    cards_html = []
    cal_rows = []
    slot_rows = []
    for i, s in enumerate(sensors):
        box_cls = "sbox alert-red" if s["level"] == 2 else ("sbox alert-orange" if s["level"] == 1 else "sbox")
        t_col = "#ff3b30" if s["level"] == 2 else ("#ff9500" if s["level"] == 1 else "#34c759")
        badge = (
            "<span class='badge badge-red'>🚨 超阈值2报警</span>" if s["level"] == 2
            else ("<span class='badge badge-orange'>⚠️ 超阈值1预警</span>" if s["level"] == 1
                  else "<span class='badge badge-green'>正常</span>")
        )
        cards_html.append(
            f"<div class='{box_cls}'><div class='sb-header'>"
            f"<div class='sname'>[A{s['slot']}] {html.escape(s['name'])}</div>"
            f"<div class='stemp-box'><span class='stemp' style='color:{t_col};'>{s['curr']:.1f} ℃</span> {badge}</div>"
            f"</div><div class='sinfo'><div>ROM: {s['rom']}</div>"
            f"<div>原始: {s['raw']:.1f} ℃ (偏差: {s['offset']:+.1f} ℃)</div></div>"
            f"<div class='sthreshold'><div>阈值1 (橙色): <b>{s['min1']:.1f} ~ {s['max1']:.1f} ℃</b></div>"
            f"<div>阈值2 (红色): <b>{s['min2']:.1f} ~ {s['max2']:.1f} ℃</b></div></div></div>"
        )
        cal_rows.append(
            f"<tr style='border-bottom:1px solid #f0f0f0;height:38px;'>"
            f"<td><b>A{s['slot']}</b></td>"
            f"<td><span style='color:{t_col};font-weight:bold;'>{s['curr']:.1f}</span></td>"
            f"<td><input type='number' step='0.1' min='-30.0' max='30.0' name='offset_{i}' value='{s['offset']:.1f}' class='tin' style='width:46px;'></td>"
            f"<td style='border-left:1px solid #e0e0e0;'><input type='number' step='0.5' min='-50.0' max='125.0' name='min1_{i}' value='{s['min1']:.1f}' class='tin' style='width:42px;'></td>"
            f"<td style='border-right:1px solid #e0e0e0;'><input type='number' step='0.5' min='-50.0' max='125.0' name='max1_{i}' value='{s['max1']:.1f}' class='tin' style='width:42px;'></td>"
            f"<td><input type='number' step='0.5' min='-50.0' max='125.0' name='min2_{i}' value='{s['min2']:.1f}' class='tin' style='width:42px;'></td>"
            f"<td><input type='number' step='0.5' min='-50.0' max='125.0' name='max2_{i}' value='{s['max2']:.1f}' class='tin' style='width:42px;'></td></tr>"
        )
        opts = "".join(
            f"<option value='{opt}'{' selected' if s['slot'] == opt else ''}>A{opt}</option>"
            for opt in range(1, 9)
        )
        slot_rows.append(
            f"<tr style='border-bottom:1px solid #e6f4ec;height:36px;'>"
            f"<td><b>A{s['slot']}</b></td><td>IO{s['pin']}</td>"
            f"<td style='font-weight:bold;color:#007aff;'>{s['curr']:.1f} ℃</td>"
            f"<td style='font-family:monospace;color:#666;'>{s['rom'][-5:]}</td>"
            f"<td><select name='slot_{i}' class='tin' style='width:64px;font-weight:bold;'>{opts}</select></td></tr>"
        )

    tft_preview = render_tft_preview(sensors, theme, rotation, grid_order)
    rot_names = {0: "纵向 - 正向 (240×320)", 1: "横向 - 正向 (320×240)", 2: "纵向 - 反向180° (240×320)", 3: "横向 - 反向180° (320×240)"}

    return f"""<!DOCTYPE html><html><head><meta charset='utf-8'><title>ESP-12F 温度监测仪 (Web 预览仿真)</title>
<meta name='viewport' content='width=device-width, initial-scale=1'>
<style>
body{{font-family:-apple-system,BlinkMacSystemFont,'Segoe UI',Roboto,Arial,sans-serif;background:#f0f2f5;padding:15px;margin:0;text-align:center;}}
.card{{background:white;max-width:560px;margin:10px auto;padding:18px;border-radius:12px;box-shadow:0 4px 12px rgba(0,0,0,0.08);box-sizing:border-box;}}
h1{{font-size:20px;color:#222;margin:5px 0;}}p.sub{{color:#888;font-size:13px;margin:4px 0 12px 0;}}
.sbox{{background:#f8f9fa;border:1.5px solid #e9ecef;border-radius:10px;padding:12px 14px;margin:10px 0;text-align:left;box-sizing:border-box;}}
.sbox.alert-orange{{background:#fffdf5;border-color:#ff9500;}}.sbox.alert-red{{background:#fff5f5;border-color:#ff3b30;}}
.sb-header{{display:flex;justify-content:space-between;align-items:center;margin-bottom:6px;}}
.sname{{font-weight:bold;color:#222;font-size:15px;}}.stemp-box{{display:flex;align-items:center;gap:6px;}}
.stemp{{font-size:22px;font-weight:bold;line-height:1;}}
.badge{{display:inline-block;padding:2px 6px;border-radius:4px;font-size:11px;font-weight:bold;color:white;white-space:nowrap;}}
.badge-green{{background:#34c759;}}.badge-orange{{background:#ff9500;}}.badge-red{{background:#ff3b30;}}
.sinfo{{display:flex;justify-content:space-between;flex-wrap:wrap;font-size:11px;color:#666;line-height:1.5;gap:4px;}}
.sthreshold{{font-size:11px;color:#555;margin-top:6px;padding-top:6px;border-top:1px dashed #e5e5e5;display:flex;justify-content:space-between;flex-wrap:wrap;gap:4px;}}
.btn{{display:inline-block;padding:9px 16px;margin:6px 4px;font-size:13px;text-decoration:none;border-radius:6px;color:white;background:#007aff;}}
.btn-ota{{background:#34c759;}}.btn-reset{{background:#ff3b30;}}
.tin{{padding:4px 2px;border:1px solid #ccc;border-radius:4px;text-align:center;font-size:12px;box-sizing:border-box;}}
</style>
<script>
var upSec={up_sec};
function fmtUp(s){{var d=Math.floor(s/86400),h=Math.floor((s%86400)/3600),m=Math.floor((s%3600)/60),sec=s%60;
if(d>0)return d+'天 '+(h<10?'0':'')+h+'小时 '+(m<10?'0':'')+m+'分 '+(sec<10?'0':'')+sec+'秒';
if(h>0)return h+'小时 '+(m<10?'0':'')+m+'分 '+(sec<10?'0':'')+sec+'秒';
return m+'分 '+(sec<10?'0':'')+sec+'秒';}}
setInterval(function(){{upSec++;var el=document.getElementById('uptime-box');if(el)el.innerText=fmtUp(upSec);}},1000);
</script></head><body><div class='card'>
<div style='background:#fffbeb;border:1px solid #f59e0b;color:#92400e;font-size:12px;padding:6px 10px;border-radius:6px;margin-bottom:10px;'>
🧪 <b>本地 Web 预览仿真模式</b>（数据与交互均在内存中实时模拟，无需真实硬件）</div>
<h1>🌡️ DS18B20 温度监测器</h1>
<p class='sub'>在线探头: <b>{len(sensors)}</b> 个 | IP: 127.0.0.1 <a href='/' style='display:inline-block;padding:2px 8px;font-size:11px;background:#007aff;color:white;text-decoration:none;border-radius:4px;margin-left:4px;'>🔄 刷新数据</a></p>
{tft_preview}
<div style='background:#f4f6f8;border:1px solid #e1e4e8;border-radius:8px;padding:10px 14px;margin:12px 0;text-align:left;display:flex;justify-content:space-between;align-items:center;'>
<div><div style='font-size:13px;font-weight:bold;color:#333;'>⏱️ 系统累计运行时间</div><div style='font-size:11px;color:#888;'>模拟上电累计计时</div></div>
<div style='font-size:14px;font-weight:bold;color:#007aff;font-family:monospace;' id='uptime-box'>{format_uptime(up_sec)}</div></div>
<div style='background:#fef5f7;border:1.5px solid #ff2d55;border-radius:10px;padding:14px;margin:12px 0;text-align:center;'>
<div style='font-size:13px;font-weight:bold;color:#ff2d55;'>🍎 Apple HomeKit 专属设备配对码</div>
<div style='font-size:28px;font-weight:bold;color:#1c1c1e;letter-spacing:3px;margin:6px 0;font-family:monospace;'>021-82-017</div>
<div style='font-size:12px;color:#555;'>配件名称: <b>温度监测器-SIM0</b> | 硬件 ChipID: <b>0xSIM12F</b></div></div>
{''.join(cards_html)}

<div style='background:#fdfaf2;border:1.5px solid #ff9500;border-radius:10px;padding:14px;margin:15px 0;text-align:left;'>
<div style='font-size:14px;font-weight:bold;color:#d97706;margin-bottom:8px;'>⚙️ 探头参数配置 (偏差补偿 & 双套温控阈值)</div>
<form method='POST' action='/calibrate'><div style='overflow-x:auto;'>
<table style='width:100%;border-collapse:collapse;font-size:12px;min-width:390px;text-align:center;'>
<tr style='background:#f4f5f7;color:#555;font-weight:bold;height:30px;border-bottom:1px solid #ddd;'>
<th>探头</th><th>实时</th><th>偏差(℃)</th><th colspan='2' style='background:#fff9eb;color:#d97706;'>阈值1 (橙色)</th><th colspan='2' style='background:#fef2f2;color:#dc2626;'>阈值2 (红色)</th></tr>
<tr style='background:#fafafa;color:#888;font-size:11px;height:24px;'><td></td><td></td><td></td><td>下限</td><td>上限</td><td>下限</td><td>上限</td></tr>
{''.join(cal_rows)}</table></div>
<button type='submit' class='btn' style='background:#ff9500;width:100%;margin-top:12px;padding:10px;font-size:14px;border:none;cursor:pointer;'>💾 保存探头偏差与双套温控阈值</button></form></div>

<div style='background:#f2fbf7;border:1.5px solid #34c759;border-radius:10px;padding:14px;margin:15px 0;text-align:left;'>
<div style='font-size:14px;font-weight:bold;color:#1b873f;margin-bottom:8px;'>🔢 传感器槽位编号设置 (A1 ~ A8)</div>
<form method='POST' action='/set-slots' onsubmit='return checkSlotDup();'><div style='overflow-x:auto;'>
<table style='width:100%;border-collapse:collapse;font-size:12px;text-align:center;'>
<tr style='background:#e9f7ef;color:#333;font-weight:bold;height:28px;border-bottom:1px solid #ccebd8;'>
<th>当前</th><th>总线</th><th>实时温度</th><th>ROM 后4位</th><th>目标编号</th></tr>
{''.join(slot_rows)}</table></div>
<button type='submit' class='btn' style='background:#34c759;width:100%;margin-top:12px;padding:10px;font-size:14px;border:none;cursor:pointer;'>💾 保存编号排序并模拟重启生效</button>
<script>function checkSlotDup(){{var sels=document.querySelectorAll('select[name^="slot_"]');var seen={{}};for(var i=0;i<sels.length;i++){{var v=sels[i].value;if(seen[v]){{alert('存在重复的编号 A'+v+'，请为每个传感器选择不同的编号！');return false;}}seen[v]=true;}}return true;}}</script>
</form></div>

<div style='background:#ffffff;border:1.5px solid #10b981;border-radius:10px;padding:14px;margin:15px 0;text-align:left;'>
<div style='display:flex;justify-content:space-between;align-items:center;margin-bottom:8px;flex-wrap:wrap;gap:6px;'>
<div style='font-size:14px;font-weight:bold;color:#059669;'>📈 历史温度变化曲线</div>
<div style='display:flex;gap:4px;flex-wrap:wrap;' id='h-btns'>
<button type='button' onclick='loadHist(1,this)' class='hb' style='padding:4px 8px;font-size:11px;border:1px solid #10b981;border-radius:4px;background:#fff;color:#059669;cursor:pointer;'>1小时</button>
<button type='button' onclick='loadHist(6,this)' class='hb' style='padding:4px 8px;font-size:11px;border:1px solid #10b981;border-radius:4px;background:#fff;color:#059669;cursor:pointer;'>6小时</button>
<button type='button' onclick='loadHist(24,this)' class='hb' style='padding:4px 8px;font-size:11px;border:1px solid #10b981;border-radius:4px;background:#10b981;color:#fff;cursor:pointer;'>24小时</button>
<button type='button' onclick='loadHist(0,this)' class='hb' style='padding:4px 8px;font-size:11px;border:1px solid #10b981;border-radius:4px;background:#fff;color:#059669;cursor:pointer;'>全部</button>
<button type='button' onclick='clearHist()' style='padding:4px 8px;font-size:11px;border:1px solid #ef4444;border-radius:4px;background:#fff;color:#ef4444;cursor:pointer;'>清空</button>
</div></div>
<div id='h-info' style='font-size:11px;color:#666;margin-bottom:6px;'>正在加载历史数据...</div>
<canvas id='h-canvas' width='540' height='240' style='width:100%;height:220px;border:1px solid #e5e7eb;border-radius:6px;background:#fafafa;touch-action:none;'></canvas>
<div id='h-legend' style='display:flex;flex-wrap:wrap;gap:6px;margin-top:8px;font-size:11px;'></div>
<div id='h-tip' style='font-size:11px;color:#333;margin-top:6px;min-height:16px;font-family:monospace;'></div>
</div>
<script>(function(){{
var cols=['#e11d48','#2563eb','#16a34a','#d97706','#9333ea','#0891b2','#db2777','#4b5563'];
var vis=[1,1,1,1,1,1,1,1],recs=[],curH=24;
var cv=document.getElementById('h-canvas'),ctx=cv.getContext('2d');
function fmtT(ts){{var d=new Date(ts*1000);return ('0'+(d.getMonth()+1)).slice(-2)+'-'+('0'+d.getDate()).slice(-2)+' '+('0'+d.getHours()).slice(-2)+':'+('0'+d.getMinutes()).slice(-2);}}
function draw(hi){{
var W=cv.width,H=cv.height,P={{l:38,r:10,t:12,b:24}};ctx.clearRect(0,0,W,H);
if(!recs.length){{ctx.fillStyle='#888';ctx.font='13px Arial';ctx.fillText('暂无历史记录',180,H/2);return;}}
var minT=1e9,maxT=-1e9;
for(var i=0;i<recs.length;i++)for(var c=0;c<8;c++){{if(!vis[c])continue;var v=recs[i].v[c];if(v!==null){{if(v<minT)minT=v;if(v>maxT)maxT=v;}}}}
if(minT>maxT){{ctx.fillStyle='#888';ctx.font='13px Arial';ctx.fillText('请至少勾选一个通道',180,H/2);return;}}
if(maxT-minT<2){{minT-=1;maxT+=1;}}else{{var pad=(maxT-minT)*0.1;minT-=pad;maxT+=pad;}}
var cw=W-P.l-P.r,ch=H-P.t-P.b;ctx.strokeStyle='#e5e7eb';ctx.lineWidth=1;ctx.fillStyle='#666';ctx.font='10px monospace';
for(var g=0;g<=4;g++){{var y=P.t+ch*g/4;ctx.beginPath();ctx.moveTo(P.l,y);ctx.lineTo(W-P.r,y);ctx.stroke();ctx.fillText((maxT-(maxT-minT)*g/4).toFixed(1),4,y+3);}}
var n=recs.length;
for(var x=0;x<=3;x++){{var idx=Math.min(n-1,Math.floor((n-1)*x/3));var px=P.l+(n>1?cw*idx/(n-1):cw/2);ctx.fillText(fmtT(recs[idx].t).slice(6),Math.max(P.l,px-14),H-6);}}
for(var c=0;c<8;c++){{if(!vis[c])continue;ctx.strokeStyle=cols[c];ctx.lineWidth=1.8;ctx.beginPath();var on=0;
for(var i=0;i<n;i++){{var v=recs[i].v[c];if(v===null){{on=0;continue;}}var px=P.l+(n>1?cw*i/(n-1):cw/2);var py=P.t+ch*(1-(v-minT)/(maxT-minT));if(!on){{ctx.moveTo(px,py);on=1;}}else ctx.lineTo(px,py);}}ctx.stroke();}}
if(hi>=0&&hi<n){{var hx=P.l+(n>1?cw*hi/(n-1):cw/2);ctx.strokeStyle='#9ca3af';ctx.setLineDash([3,3]);ctx.beginPath();ctx.moveTo(hx,P.t);ctx.lineTo(hx,P.t+ch);ctx.stroke();ctx.setLineDash([]);}}
}}
function buildLeg(){{var has=[0,0,0,0,0,0,0,0];for(var i=0;i<recs.length;i++)for(var c=0;c<8;c++)if(recs[i].v[c]!==null)has[c]=1;
var h='';for(var c=0;c<8;c++){{if(!has[c])continue;h+='<span data-c="'+c+'" style="cursor:pointer;padding:2px 6px;border-radius:4px;border:1px solid '+cols[c]+';background:'+(vis[c]?cols[c]:'#fff')+';color:'+(vis[c]?'#fff':cols[c])+';">A'+(c+1)+'</span>';}}
var lg=document.getElementById('h-legend');lg.innerHTML=h;lg.querySelectorAll('span').forEach(function(el){{el.onclick=function(){{var c=+this.getAttribute('data-c');vis[c]=vis[c]?0:1;buildLeg();draw(-1);}};}});}}
window.loadHist=function(h,btn){{curH=h;if(btn){{document.querySelectorAll('#h-btns .hb').forEach(function(b){{b.style.background='#fff';b.style.color='#059669';}});btn.style.background='#10b981';btn.style.color='#fff';}}
fetch('/history.bin?hours='+h).then(function(r){{return r.arrayBuffer();}}).then(function(buf){{
var dv=new DataView(buf),cnt=Math.floor(buf.byteLength/20);recs=[];
for(var i=0;i<cnt;i++){{var o=i*20,ts=dv.getUint32(o,true),arr=[];for(var c=0;c<8;c++){{var raw=dv.getInt16(o+4+c*2,true);arr.push(raw===-32768?null:raw/10);}}recs.push({{t:ts,v:arr}});}}
document.getElementById('h-info').innerText='共 '+cnt+' 条记录 ('+(buf.byteLength/1024).toFixed(1)+' KB)'+(cnt?(' | '+fmtT(recs[0].t)+' ~ '+fmtT(recs[cnt-1].t)):'');
buildLeg();draw(-1);}});}};
window.clearHist=function(){{if(!confirm('确认清空全部历史温度曲线记录吗？'))return;fetch('/clear-history',{{method:'POST'}}).then(function(){{loadHist(curH,null);}});}};
function onPtr(e){{if(!recs.length)return;var rc=cv.getBoundingClientRect();var cx=(e.touches?e.touches[0].clientX:e.clientX)-rc.left;var rx=(cx/rc.width)*cv.width;var idx=Math.round((rx-38)/(cv.width-48)*(recs.length-1));idx=Math.max(0,Math.min(recs.length-1,idx));draw(idx);var r=recs[idx],s=fmtT(r.t)+' | ';for(var c=0;c<8;c++)if(r.v[c]!==null)s+='A'+(c+1)+':'+r.v[c].toFixed(1)+'℃ ';document.getElementById('h-tip').innerText=s;}}
cv.addEventListener('mousemove',onPtr);cv.addEventListener('touchmove',onPtr);loadHist(24,null);
}})();</script>

<div style='background:#f0f8ff;border:1.5px solid #007aff;border-radius:10px;padding:14px;margin:15px 0;text-align:left;'>
<div style='font-size:14px;font-weight:bold;color:#007aff;margin-bottom:8px;'>⏱️ 采集与上报周期分别设置</div>
<form method='POST' action='/set-interval'>
<div style='display:flex;justify-content:space-between;align-items:center;margin:8px 0;'><div>1. 探头采集周期:</div><div><input type='number' name='sample_interval' min='1000' max='60000' step='500' value='{sample_ms}' class='tin' style='width:80px;'> ms</div></div>
<div style='display:flex;justify-content:space-between;align-items:center;margin:8px 0;'><div>2. HomeKit 上报周期:</div><div><input type='number' name='report_interval' min='1000' max='60000' step='500' value='{report_ms}' class='tin' style='width:80px;'> ms</div></div>
<div style='display:flex;justify-content:space-between;align-items:center;margin:8px 0;'><div><div>3. 历史曲线记录周期:</div><div style='font-size:11px;color:#888;'>10000~3600000 ms (默认 120000ms 即2分钟)</div></div><div><input type='number' name='history_interval' min='10000' max='3600000' step='5000' value='{hist_ms}' class='tin' style='width:80px;'> ms</div></div>
<button type='submit' class='btn' style='background:#007aff;width:100%;margin-top:8px;padding:10px;border:none;cursor:pointer;'>💾 保存周期设置</button></form></div>

<div style='background:#f6f5ff;border:1.5px solid #5856d6;border-radius:10px;padding:14px;margin:15px 0;text-align:left;'>
<div style='font-size:14px;font-weight:bold;color:#5856d6;margin-bottom:8px;'>📺 3.2寸大屏显示设置 (方向 & 亮度主题)</div>
<div style='font-size:12px;color:#555;margin-bottom:6px;'>当前方向：<b>{rot_names.get(rotation, '')}</b></div>
<form method='POST' action='/set-rotation' style='display:grid;grid-template-columns:1fr 1fr;gap:8px;margin-bottom:12px;'>
<button type='submit' name='rotation' value='1' class='btn' style='margin:0;border:none;cursor:pointer;background:{"#5856d6" if rotation==1 else "#a5a4e8"};'>↔️ 横向 - 正向</button>
<button type='submit' name='rotation' value='3' class='btn' style='margin:0;border:none;cursor:pointer;background:{"#5856d6" if rotation==3 else "#a5a4e8"};'>🔄 横向 - 反向180°</button>
<button type='submit' name='rotation' value='0' class='btn' style='margin:0;border:none;cursor:pointer;background:{"#5856d6" if rotation==0 else "#a5a4e8"};'>↕️ 纵向 - 正向</button>
<button type='submit' name='rotation' value='2' class='btn' style='margin:0;border:none;cursor:pointer;background:{"#5856d6" if rotation==2 else "#a5a4e8"};'>🔁 纵向 - 反向180°</button>
</form>
<form method='POST' action='/set-theme' style='display:flex;gap:8px;margin-bottom:12px;'>
<button type='submit' name='theme' value='0' class='btn' style='flex:1;margin:0;border:none;cursor:pointer;background:{"#5856d6" if theme==0 else "#a5a4e8"};'>☀️ 明亮白底 (最亮)</button>
<button type='submit' name='theme' value='1' class='btn' style='flex:1;margin:0;border:none;cursor:pointer;background:{"#5856d6" if theme==1 else "#a5a4e8"};'>🌙 荧光深色 (提亮)</button>
</form>
<div style='font-size:12px;color:#555;margin-bottom:6px;padding-top:10px;border-top:1px dashed #d8d6f5;'>当前格子排列：<b>{"➡️ 按行排 (A1/A2, A3/A4, A5/A6, A7/A8)" if grid_order==1 else "⬇️ 按列排 (A1/A5, A2/A6, A3/A7, A4/A8)"}</b></div>
<form method='POST' action='/set-grid-order' style='display:flex;gap:8px;'>
<button type='submit' name='grid_order' value='0' class='btn' style='flex:1;margin:0;border:none;cursor:pointer;background:{"#5856d6" if grid_order==0 else "#a5a4e8"};'>⬇️ 按列 (A1/A5, A2/A6)</button>
<button type='submit' name='grid_order' value='1' class='btn' style='flex:1;margin:0;border:none;cursor:pointer;background:{"#5856d6" if grid_order==1 else "#a5a4e8"};'>➡️ 按行 (A1/A2, A3/A4)</button>
</form></div>
</div></body></html>"""


class PreviewHandler(BaseHTTPRequestHandler):
    def log_message(self, format: str, *args) -> None:
        pass  # 保持控制台清爽

    def _send_html(self, body: str, status: int = 200) -> None:
        data = body.encode("utf-8")
        self.send_response(status)
        self.send_header("Content-Type", "text/html; charset=utf-8")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def _redirect_home(self, msg: str) -> None:
        self._send_html(
            f"<!DOCTYPE html><html><head><meta charset='utf-8'><meta http-equiv='refresh' content='1;url=/'>"
            f"<style>body{{font-family:Arial,sans-serif;background:#f0f2f5;padding:40px;text-align:center;}}</style></head>"
            f"<body><h3>{msg}</h3><p>1秒后自动返回...</p><a href='/'>立即返回</a></body></html>"
        )

    def do_GET(self) -> None:
        parsed = urlparse(self.path)
        if parsed.path == "/":
            self._send_html(render_home_html())
        elif parsed.path == "/history.bin":
            qs = parse_qs(parsed.query)
            hours = int(qs.get("hours", ["24"])[0])
            cutoff = int(time.time()) - hours * 3600 if hours > 0 else 0
            with STATE.lock:
                payload = b"".join(struct.pack("<I8h", ts, *temps) for ts, temps in STATE.history if ts >= cutoff)
            self.send_response(200)
            self.send_header("Content-Type", "application/octet-stream")
            self.send_header("Content-Length", str(len(payload)))
            self.end_headers()
            self.wfile.write(payload)
        else:
            self.send_error(404)

    def do_POST(self) -> None:
        length = int(self.headers.get("Content-Length", "0"))
        raw = self.rfile.read(length).decode("utf-8", errors="replace")
        form = parse_qs(raw)
        path = urlparse(self.path).path

        with STATE.lock:
            if path == "/set-slots":
                ordered = sorted(STATE.sensors, key=lambda x: x["slot"])
                new_slots = [int(form[f"slot_{i}"][0]) for i in range(len(ordered))]
                if len(set(new_slots)) != len(new_slots):
                    self._redirect_home("⚠️ 编号重复，未保存")
                    return
                for s, ns in zip(ordered, new_slots):
                    s["slot"] = ns
                STATE._seed_history()
                self._redirect_home("✅ 传感器槽位编号已更新")
            elif path == "/calibrate":
                ordered = sorted(STATE.sensors, key=lambda x: x["slot"])
                for i, s in enumerate(ordered):
                    if f"offset_{i}" in form:
                        val = float(form[f"offset_{i}"][0])
                        if -30.0 <= val <= 30.0:
                            s["offset"] = val
                    for key in ("min1", "max1", "min2", "max2"):
                        if f"{key}_{i}" in form:
                            val = float(form[f"{key}_{i}"][0])
                            if -50.0 <= val <= 125.0:
                                s[key] = val
                self._redirect_home("✅ 探头参数已保存")
            elif path == "/set-interval":
                s_val = int(form.get("sample_interval", [STATE.sample_interval_ms])[0])
                r_val = int(form.get("report_interval", [STATE.report_interval_ms])[0])
                h_val = int(form.get("history_interval", [STATE.history_interval_ms])[0])
                if 1000 <= s_val <= 60000:
                    STATE.sample_interval_ms = s_val
                if 1000 <= r_val <= 60000:
                    STATE.report_interval_ms = r_val
                if 10000 <= h_val <= 3600000:
                    STATE.history_interval_ms = h_val
                self._redirect_home("⏱️ 周期设置已更新")
            elif path == "/set-rotation":
                STATE.screen_rotation = int(form.get("rotation", [STATE.screen_rotation])[0])
                self._redirect_home("📺 屏幕方向已更新")
            elif path == "/set-theme":
                STATE.screen_theme = int(form.get("theme", [STATE.screen_theme])[0])
                self._redirect_home("🎨 屏幕主题已切换")
            elif path == "/set-grid-order":
                val = int(form.get("grid_order", [STATE.screen_grid_order])[0])
                if val in (0, 1):
                    STATE.screen_grid_order = val
                self._redirect_home("📐 屏幕格子排列已更新")
            elif path == "/clear-history":
                STATE.history.clear()
                self.send_response(200)
                self.send_header("Content-Type", "application/json")
                self.end_headers()
                self.wfile.write(b'{"ok":true}')
            else:
                self.send_error(404)


def main() -> None:
    parser = argparse.ArgumentParser(description="ESP-12F 温度监测站本地 Web 预览仿真工具")
    parser.add_argument("--port", type=int, default=8080, help="监听端口 (默认 8080)")
    parser.add_argument("--no-browser", action="store_true", help="启动后不自动打开浏览器")
    args = parser.parse_args()

    url = f"http://127.0.0.1:{args.port}/"
    server = ThreadingHTTPServer(("127.0.0.1", args.port), PreviewHandler)
    print(f"[Web Preview] 本地仿真预览已启动: {url} (按 Ctrl+C 停止)")
    if not args.no_browser:
        threading.Timer(0.5, lambda: webbrowser.open(url)).start()
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        print("\n[Web Preview] 已停止。")


if __name__ == "__main__":
    main()

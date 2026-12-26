#!/usr/bin/env python3
from http.server import BaseHTTPRequestHandler, HTTPServer
import json
state = {'print': 'idle', 'paused': False, 'unavailable': False, 'malformed': False, 'idle_timeout': 'Ready', 'probe': False}
class H(BaseHTTPRequestHandler):
    def do_GET(self):
        if state['unavailable']:
            self.send_response(503); self.send_header('Content-Length','0'); self.end_headers(); return
        if state['malformed']:
            body = json.dumps({'result': {'status': {'webhooks': {'state': 'ready'}}}}).encode()
            self.send_response(200); self.send_header('Content-Length',str(len(body))); self.end_headers(); self.wfile.write(body); return
        status = {
            'webhooks': {'state': 'ready'},
            'print_stats': {'state': state['print']},
            'pause_resume': {'is_paused': state['paused']},
            'idle_timeout': {'state': state['idle_timeout'], 'printing_time': 0.0},
            'manual_probe': {'is_active': state['probe']},
            'display_status': {'progress': 0.25},
            'virtual_sdcard': {'progress': 0.20},
            'temperature_sensor mainboard_mcu': {'temperature': 35.1},
            'temperature_sensor toolhead_mcu': {'temperature': 40.2},
            'extruder': {'temperature': 205.3},
            'heater_bed': {'temperature': 60.4},
            'mcu': {'mcu_constants': {'MCU': 'stm32f446xx'}},
            'mcu eboard': {},
            'mcu eheaterboard': {'mcu_constants': {'MCU': 'stm32g0b1xx'}},
            'mcu levelboard': {},
        }
        body = json.dumps({'result': {'status': status}}).encode()
        self.send_response(200); self.send_header('Content-Type','application/json'); self.send_header('Content-Length',str(len(body))); self.end_headers(); self.wfile.write(body)
    def do_POST(self):
        if self.path.startswith('/printer/gcode/script'):
            state['gcode'] = self.path.split('script=',1)[-1]
            self.send_response(200); self.send_header('Content-Length','0'); self.end_headers(); return
        action = self.path.rsplit('/',1)[-1]
        if action == 'paused': state['print'] = 'idle'; state['paused'] = True
        elif action == 'gcode': state['idle_timeout'] = 'Printing'
        elif action == 'probe': state['probe'] = True
        elif action == 'unavailable': state['unavailable'] = True
        elif action == 'malformed': state['malformed'] = True
        elif action == 'idle': state['print'] = 'idle'; state['paused'] = False; state['unavailable'] = False; state['malformed'] = False; state['idle_timeout'] = 'Ready'; state['probe'] = False
        else: state['print'] = action; state['paused'] = False
        self.send_response(200); self.send_header('Content-Length','0'); self.end_headers()
    def log_message(self, *args): pass
HTTPServer(('127.0.0.1', 17125), H).serve_forever()

#!/usr/bin/env python3
"""
gh_cef_helper.py — 64-bit Linux WebKit2GTK overlay helper for Ghosting Mod: Renewed.
Spawned by 32-bit client.so (gh_cef_ui.cpp) over newline-delimited JSON stdin/stdout.
Provides the exact same window.bttrui JS bridge, transparent 3D background compositing,
and click-through HUD mode as Windows WebView2, using the shared ui/bttrui/ frontend.
"""
import json
import os
import sys
import threading

try:
    import gi
    gi.require_version("Gtk", "3.0")
    try:
        gi.require_version("WebKit2", "4.1")
    except ValueError:
        gi.require_version("WebKit2", "4.0")
    from gi.repository import Gtk, Gdk, GLib, WebKit2
    import cairo
except Exception as exc:
    sys.stderr.write(f"[gh_cef_helper] WebKit2GTK unavailable: {exc}\n")
    sys.exit(2)


BOOTSTRAP_JS = r"""
(function(){
  if (window.bttrui) return;
  var nextId = 1, pending = {}, listeners = [], lastState = null;
  function postRaw(o) {
    if (window.webkit && window.webkit.messageHandlers && window.webkit.messageHandlers.bttrui) {
      window.webkit.messageHandlers.bttrui.postMessage(JSON.stringify(o));
    }
  }
  function req(type, payload) {
    return new Promise(function(resolve) {
      var id = nextId++;
      pending[id] = resolve;
      var m = Object.assign({}, payload || {}, { id: id, type: type });
      postRaw(m);
    });
  }
  window.__bttruiReceive = function(msg) {
    if (!msg || typeof msg !== 'object') return;
    if (msg.type === 'state' && msg.data) {
      lastState = msg.data;
      for (var i = 0; i < listeners.length; i++) {
        try { listeners[i](lastState); } catch (e) {}
      }
      return;
    }
    if (msg.id && pending[msg.id]) {
      var r = pending[msg.id];
      delete pending[msg.id];
      r(msg.data);
    }
  };
  window.bttrui = {
    cmd: function(c){ postRaw({type:'cmd',value:String(c||'')}); },
    menuCmd: function(c){ postRaw({type:'menuCmd',value:String(c||'')}); },
    openNative: function(c){ postRaw({type:'openNative',value:String(c||'')}); },
    openMyDemos: function(){ postRaw({type:'openMyDemos'}); },
    getServers: function(){ return req('getServers'); },
    refreshServers: function(){ postRaw({type:'refreshServers'}); },
    addServer: function(a){ return req('addServer',{value:String(a||'')}); },
    removeServer: function(a){ return req('removeServer',{value:String(a||'')}); },
    connectServer: function(a){ return req('connectServer',{value:String(a||'')}); },
    disconnectServer: function(){ postRaw({type:'disconnectServer'}); },
    startRace: function(){ postRaw({type:'startRace'}); },
    setCvar: function(n,v){ postRaw({type:'setCvar',name:String(n||''),value:String(v==null?'':v)}); },
    reload: function(){ postRaw({type:'reload'}); },
    setEnabled: function(e){ postRaw({type:'setEnabled',enabled:!!e}); },
    getState: function(){ return req('getState'); },
    getSaves: function(){ return req('getSaves'); },
    deleteSave: function(n){ return req('deleteSave',{value:String(n||'')}); },
    getChapters: function(){ return req('getChapters'); },
    getCvars: function(names){ var l = Array.isArray(names) ? names.join(',') : String(names||''); return req('getCvars',{value:l}); },
    onState: function(cb){ listeners.push(cb); if (lastState) { try { cb(lastState); } catch(e){} } return function(){ var idx = listeners.indexOf(cb); if (idx >= 0) listeners.splice(idx, 1); }; }
  };
})();
"""


class OverlayApp:
    def __init__(self, ui_dir: str):
        self.ui_dir = os.path.abspath(ui_dir)
        self.mode = "hidden"

        self.win = Gtk.Window(type=Gtk.WindowType.TOPLEVEL)
        self.win.set_title("GhCefUI_Overlay")
        self.win.set_decorated(False)
        self.win.set_skip_taskbar_hint(True)
        self.win.set_skip_pager_hint(True)
        self.win.set_keep_above(True)
        self.win.set_app_paintable(True)

        screen = self.win.get_screen()
        visual = screen.get_rgba_visual()
        if visual is not None:
            self.win.set_visual(visual)

        ucm = WebKit2.UserContentManager()
        ucm.add_script(WebKit2.UserScript(
            BOOTSTRAP_JS,
            WebKit2.UserContentInjectedFrames.TOP_FRAME,
            WebKit2.UserScriptInjectionTime.START,
            None, None
        ))
        ucm.register_script_message_handler("bttrui")
        ucm.connect("script-message-received::bttrui", self.on_js_message)

        self.webview = WebKit2.WebView.new_with_user_content_manager(ucm)
        self.webview.set_background_color(Gdk.RGBA(0.0, 0.0, 0.0, 0.0))
        settings = self.webview.get_settings()
        settings.set_enable_javascript(True)
        settings.set_enable_developer_extras(True)
        settings.set_allow_file_access_from_file_urls(True)
        settings.set_allow_universal_access_from_file_urls(True)

        self.win.add(self.webview)
        self.win.connect("key-press-event", self.on_key_press)
        self.win.connect("destroy", Gtk.main_quit)

        index_url = "file://" + os.path.join(self.ui_dir, "index.html")
        self.webview.load_uri(index_url)

        # Inform client.so we are ready
        self.send_to_game({"type": "ready"})

        reader = threading.Thread(target=self.stdin_loop, daemon=True)
        reader.start()

    def send_to_game(self, obj):
        try:
            sys.stdout.write(json.dumps(obj, separators=(",", ":")) + "\n")
            sys.stdout.flush()
        except Exception:
            pass

    def on_js_message(self, _ucm, js_result):
        try:
            raw = js_result.get_js_value().to_string()
            sys.stdout.write(raw + "\n")
            sys.stdout.flush()
        except Exception:
            pass

    def on_key_press(self, _win, event):
        if event.keyval == Gdk.KEY_Escape:
            self.send_to_game({"type": "accel", "value": "escape"})
            return True
        if event.keyval in (Gdk.KEY_grave, Gdk.KEY_asciitilde):
            self.send_to_game({"type": "accel", "value": "console"})
            return True
        if event.keyval == Gdk.KEY_F9:
            self.send_to_game({"type": "accel", "value": "toggle"})
            return True
        if event.keyval == Gdk.KEY_F5:
            self.webview.reload()
            return True
        return False

    def apply_mode(self, mode: str, width: int, height: int):
        if width > 0 and height > 0:
            self.win.resize(width, height)
        if mode == self.mode:
            return
        self.mode = mode
        if mode == "hidden":
            self.win.hide()
        elif mode == "hud":
            self.win.set_accept_focus(False)
            self.win.show_all()
            self.win.input_shape_combine_region(cairo.Region())
        elif mode == "menu":
            self.win.set_accept_focus(True)
            self.win.show_all()
            self.win.input_shape_combine_region(None)
            self.win.present()

    def handle_game_line(self, line: str):
        try:
            msg = json.loads(line)
        except Exception:
            return False
        mtype = msg.get("type")
        if mtype == "mode":
            self.apply_mode(msg.get("mode", "hidden"), int(msg.get("w", 0)), int(msg.get("h", 0)))
        elif mtype == "reload":
            self.webview.reload()
        elif mtype == "quit":
            Gtk.main_quit()
        else:
            payload = json.dumps(msg, separators=(",", ":"))
            self.webview.run_javascript(f"window.__bttruiReceive&&window.__bttruiReceive({payload});", None, None)
        return False

    def stdin_loop(self):
        for line in sys.stdin:
            line = line.strip()
            if line:
                GLib.idle_add(self.handle_game_line, line)
        GLib.idle_add(Gtk.main_quit)


def main():
    if len(sys.argv) < 2:
        sys.exit(1)
    OverlayApp(sys.argv[1])
    Gtk.main()


if __name__ == "__main__":
    main()

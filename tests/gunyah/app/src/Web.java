package dev.erhai.check;

import android.app.Activity;
import android.os.Bundle;
import android.util.Log;
import android.webkit.ConsoleMessage;
import android.webkit.WebChromeClient;
import android.webkit.WebView;

/** A page with WebGL above and a 2D canvas below, without the network. Its log lines, tag ErhaiWeb, tell the renderer, one pixel and the frames. */
public class Web extends Activity {
    private static final String PAGE = """
        <body style="margin:0;background:#fff"><canvas id=a width=360 height=300></canvas><br><canvas id=b width=360 height=300></canvas><script>
        const g = document.getElementById('a').getContext('webgl2', {preserveDrawingBuffer: true}) || document.getElementById('a').getContext('webgl', {preserveDrawingBuffer: true});
        const c = document.getElementById('b').getContext('2d');
        if (!g) console.log('no WebGL');
        else {
          const e = g.getExtension('WEBGL_debug_renderer_info');
          console.log('WebGL ' + g.getParameter(g.VERSION) + ' | ' + (e ? g.getParameter(e.UNMASKED_RENDERER_WEBGL) : g.getParameter(g.RENDERER)));
          const p = g.createProgram();
          for (const [t, s] of [[g.VERTEX_SHADER, 'attribute vec2 p; uniform float r; varying vec2 v; void main() { v = p; gl_Position = vec4(mat2(cos(r), sin(r), -sin(r), cos(r)) * p, 0, 1); }'],
                                [g.FRAGMENT_SHADER, 'precision mediump float; varying vec2 v; void main() { gl_FragColor = vec4(v * 0.5 + 0.5, 0.5, 1); }']]) {
            const x = g.createShader(t); g.shaderSource(x, s); g.compileShader(x);
            if (!g.getShaderParameter(x, g.COMPILE_STATUS)) console.log('shader: ' + g.getShaderInfoLog(x));
            g.attachShader(p, x);
          }
          g.linkProgram(p); g.useProgram(p);
          g.bindBuffer(g.ARRAY_BUFFER, g.createBuffer());
          g.bufferData(g.ARRAY_BUFFER, new Float32Array([-.8, -.8, .8, -.8, 0, .9]), g.STATIC_DRAW);
          g.enableVertexAttribArray(0); g.vertexAttribPointer(0, 2, g.FLOAT, false, 0, 0);
          let n = 0, from = performance.now();
          const frame = now => {
            g.clearColor(0, 0, .2, 1); g.clear(g.COLOR_BUFFER_BIT);
            g.uniform1f(g.getUniformLocation(p, 'r'), now / 1000);
            g.drawArrays(g.TRIANGLES, 0, 3);
            c.fillStyle = '#eee'; c.fillRect(0, 0, 360, 300);
            for (let i = 0; i < 12; i++) { c.fillStyle = `hsl(${i * 30}, 80%, 50%)`; c.beginPath(); c.arc(180 + 100 * Math.cos(now / 900 + i / 2), 150 + 100 * Math.sin(now / 900 + i / 2), 18, 0, 7); c.fill(); }
            c.fillStyle = '#000'; c.font = '24px sans-serif'; c.fillText('canvas ' + n, 20, 30);
            if (++n % 300 == 0) {
              const x = new Uint8Array(4); g.readPixels(180, 150, 1, 1, g.RGBA, g.UNSIGNED_BYTE, x);
              console.log(`${n} frames, ${(300000 / (now - from)).toFixed(1)} a second, centre ${x}, error ${g.getError()}`); from = now;
            }
            requestAnimationFrame(frame);
          };
          requestAnimationFrame(frame);
        }
        </script>""";

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        var web = new WebView(this);
        web.getSettings().setJavaScriptEnabled(true);
        web.setFitsSystemWindows(true);
        web.setWebChromeClient(new WebChromeClient() {
            @Override public boolean onConsoleMessage(ConsoleMessage m) { Log.i("ErhaiWeb", m.message()); return true; }
        });
        web.loadDataWithBaseURL("https://localhost/", PAGE, "text/html", "utf-8", null);
        setContentView(web);
    }
}

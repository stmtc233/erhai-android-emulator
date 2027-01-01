package x.gfx;

import android.app.Activity;
import android.graphics.SurfaceTexture;
import android.media.MediaPlayer;
import android.opengl.GLES20;
import android.opengl.GLSurfaceView;
import android.os.Bundle;
import android.util.Log;
import android.view.Surface;
import android.view.TextureView;
import android.widget.LinearLayout;
import android.widget.TextView;
import java.io.File;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.FloatBuffer;
import javax.microedition.khronos.egl.EGLConfig;
import javax.microedition.khronos.opengles.GL10;

/** Exercises the three guest graphics paths: HWUI text, a GLES surface, and (if files/v.mp4 exists) video decode. */
public class Main extends Activity {
    static final String TAG = "gfxprobe";

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setPadding(0, 200, 0, 200);
        TextView text = new TextView(this);
        text.setTextSize(28);
        text.setText("gfxprobe: HWUI text");
        root.addView(text);
        GLSurfaceView gl = new GLSurfaceView(this);
        gl.setEGLContextClientVersion(2);
        gl.setRenderer(new Triangle());
        root.addView(gl, new LinearLayout.LayoutParams(-1, 0, 1));
        File video = new File(getFilesDir(), "v.mp4");
        if (video.exists()) {
            TextureView view = new TextureView(this);
            view.setSurfaceTextureListener(new Player(video));
            root.addView(view, new LinearLayout.LayoutParams(-1, 0, 1));
        }
        setContentView(root);
    }

    static class Player implements TextureView.SurfaceTextureListener {
        final File file;
        MediaPlayer player;
        int frames;
        Player(File file) { this.file = file; }
        public void onSurfaceTextureAvailable(SurfaceTexture texture, int w, int h) {
            try {
                player = new MediaPlayer();
                player.setDataSource(file.getPath());
                player.setSurface(new Surface(texture));
                player.setLooping(true);
                player.setOnErrorListener((p, what, extra) -> { Log.e(TAG, "video error " + what + " " + extra); return true; });
                player.prepare();
                player.start();
                Log.i(TAG, "video started " + player.getVideoWidth() + "x" + player.getVideoHeight());
            } catch (Exception e) {
                Log.e(TAG, "video failed", e);
            }
        }
        public void onSurfaceTextureSizeChanged(SurfaceTexture t, int w, int h) {}
        public boolean onSurfaceTextureDestroyed(SurfaceTexture t) { if (player != null) player.release(); return true; }
        public void onSurfaceTextureUpdated(SurfaceTexture t) { if (++frames % 60 == 0) Log.i(TAG, "video frames " + frames); }
    }

    static class Triangle implements GLSurfaceView.Renderer {
        int program, frames;
        FloatBuffer points;

        static int shader(int type, String source) {
            int id = GLES20.glCreateShader(type);
            GLES20.glShaderSource(id, source);
            GLES20.glCompileShader(id);
            return id;
        }
        public void onSurfaceCreated(GL10 unused, EGLConfig config) {
            Log.i(TAG, "GL_RENDERER " + GLES20.glGetString(GLES20.GL_RENDERER));
            program = GLES20.glCreateProgram();
            GLES20.glAttachShader(program, shader(GLES20.GL_VERTEX_SHADER,
                "attribute vec2 p; uniform float a; void main() {"
                + " gl_Position = vec4(p.x*cos(a)-p.y*sin(a), p.x*sin(a)+p.y*cos(a), 0.0, 1.0); }"));
            GLES20.glAttachShader(program, shader(GLES20.GL_FRAGMENT_SHADER,
                "precision mediump float; void main() { gl_FragColor = vec4(1.0, 0.8, 0.0, 1.0); }"));
            GLES20.glLinkProgram(program);
            points = ByteBuffer.allocateDirect(24).order(ByteOrder.nativeOrder()).asFloatBuffer();
            points.put(new float[] {0, .8f, -.7f, -.4f, .7f, -.4f}).position(0);
        }
        public void onSurfaceChanged(GL10 unused, int w, int h) { GLES20.glViewport(0, 0, w, h); }
        public void onDrawFrame(GL10 unused) {
            GLES20.glClearColor(0f, .3f, .6f, 1f);
            GLES20.glClear(GLES20.GL_COLOR_BUFFER_BIT);
            GLES20.glUseProgram(program);
            GLES20.glUniform1f(GLES20.glGetUniformLocation(program, "a"), frames * .02f);
            int p = GLES20.glGetAttribLocation(program, "p");
            GLES20.glEnableVertexAttribArray(p);
            GLES20.glVertexAttribPointer(p, 2, GLES20.GL_FLOAT, false, 0, points);
            GLES20.glDrawArrays(GLES20.GL_TRIANGLES, 0, 3);
            if (++frames % 120 == 0) Log.i(TAG, "gl frames " + frames + " error " + GLES20.glGetError());
        }
    }
}

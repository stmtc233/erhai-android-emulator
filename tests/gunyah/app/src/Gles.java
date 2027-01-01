package dev.erhai.check;

import android.app.Activity;
import android.app.Instrumentation;
import android.opengl.EGL14;
import android.opengl.EGL15;
import android.opengl.EGLConfig;
import android.opengl.EGLContext;
import android.opengl.EGLDisplay;
import android.opengl.EGLExt;
import android.opengl.EGLSurface;
import static android.opengl.GLES30.*;
import android.os.Bundle;
import java.io.File;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.FloatBuffer;
import java.nio.file.Files;
import java.security.MessageDigest;
import java.time.Duration;
import java.util.Random;
import java.util.concurrent.ArrayBlockingQueue;
import java.util.concurrent.TimeUnit;

/**
 * am instrument -w [-e fence SECONDS] dev.erhai.check/.Gles: draws one small picture for each feature and reads it back: SHA-256 and GL error of each, and the
 * pixels in files/gl/NAME.rgba to compare two renderers. Where the answer is known, it is checked here. With fence: a thread draws numbered colours into a ring
 * of textures, a second one waits for the fence and reads them.
 */
public class Gles extends Instrumentation {
    static final int N = 128;
    private final Bundle out = new Bundle();
    private int secs, bad;
    private File dir;
    private EGLDisplay display;
    private EGLConfig config;

    @Override public void onCreate(Bundle arguments) {
        super.onCreate(arguments);
        secs = Integer.parseInt(arguments.getString("fence", "0"));
        start();
    }

    interface Draw { void run() throws Exception; }

    private EGLContext context(EGLContext shared) {
        var made = EGL14.eglCreateContext(display, config, shared, new int[] {EGL14.EGL_CONTEXT_CLIENT_VERSION, 3, EGL14.EGL_NONE}, 0);
        EGLSurface surface = EGL14.eglCreatePbufferSurface(display, config, new int[] {EGL14.EGL_WIDTH, N, EGL14.EGL_HEIGHT, N, EGL14.EGL_NONE}, 0);
        if (!EGL14.eglMakeCurrent(display, surface, surface, made)) throw new IllegalStateException("eglMakeCurrent: " + EGL14.eglGetError());
        return made;
    }

    static int program(String vertex, String fragment) {
        int p = glCreateProgram();
        for (int i = 0; i < 2; i++) {
            int s = glCreateShader(i == 0 ? GL_VERTEX_SHADER : GL_FRAGMENT_SHADER);
            glShaderSource(s, "#version 300 es\nprecision highp float;\n" + (i == 0 ? vertex : "out vec4 color;\n" + fragment));
            glCompileShader(s);
            var ok = new int[1];
            glGetShaderiv(s, GL_COMPILE_STATUS, ok, 0);
            if (ok[0] == 0) throw new IllegalStateException(glGetShaderInfoLog(s));
            glAttachShader(p, s);
        }
        glLinkProgram(p);
        glUseProgram(p);
        return p;
    }

    /** A full-screen strip without buffers. */
    static final String QUAD = "out vec2 at;\nvoid main() { at = vec2(gl_VertexID & 1, gl_VertexID >> 1); gl_Position = vec4(at * 2.0 - 1.0, 0.0, 1.0); }";
    static final String SAMPLE = "uniform sampler2D t;\nin vec2 at;\nvoid main() { color = texture(t, at); }";

    static int texture(int filter) {
        var t = new int[1];
        glGenTextures(1, t, 0);
        glBindTexture(GL_TEXTURE_2D, t[0]);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter == GL_LINEAR_MIPMAP_LINEAR ? GL_LINEAR : filter);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        return t[0];
    }

    static ByteBuffer random(int size, int seed) {
        var data = new byte[size];
        new Random(seed).nextBytes(data);
        return (ByteBuffer) ByteBuffer.allocateDirect(size).put(data).rewind();
    }

    static FloatBuffer floats(float... values) {
        return (FloatBuffer) ByteBuffer.allocateDirect(values.length * 4).order(ByteOrder.nativeOrder()).asFloatBuffer().put(values).rewind();
    }

    static int frame(int texture) {
        var f = new int[1];
        glGenFramebuffers(1, f, 0);
        glBindFramebuffer(GL_FRAMEBUFFER, f[0]);
        if (texture != 0) glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
        return f[0];
    }

    private byte[] test(String name, Draw draw) {
        var pixels = ByteBuffer.allocateDirect(N * N * 4);
        String result;
        try {
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
            glViewport(0, 0, N, N);
            glDisable(GL_BLEND);
            glDisable(GL_DEPTH_TEST);
            glBindBuffer(GL_ARRAY_BUFFER, 0);
            for (int i = 0; i < 4; i++) { glDisableVertexAttribArray(i); glVertexAttribDivisor(i, 0); }
            glClearColor(.1f, .2f, .3f, 1);
            glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
            while (glGetError() != GL_NO_ERROR) { }
            draw.run();
            glReadPixels(0, 0, N, N, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
            var data = new byte[N * N * 4];
            pixels.get(data);
            Files.write(new File(dir, name + ".rgba").toPath(), data);
            int error = glGetError();
            var hash = new StringBuilder();
            for (int i = 0; i < 6; i++) hash.append(String.format("%02x", MessageDigest.getInstance("SHA-256").digest(data)[i]));
            result = hash + (error == 0 ? "" : " GL error 0x" + Integer.toHexString(error));
            if (error != 0) bad++;
            out.putString("gl " + name, result);
            return data;
        } catch (Exception e) {
            bad++;
            out.putString("gl " + name, "FAILED " + String.valueOf(e.getMessage()).replace('\n', ' '));
            return null;
        }
    }

    private void expect(String name, byte[] data, int x, int y, int r, int g, int b) {
        if (data == null) return;
        int at = (y * N + x) * 4;
        int[] want = {r, g, b};
        for (int i = 0; i < 3; i++)
            if (Math.abs((data[at + i] & 255) - want[i]) > 2) {
                bad++;
                out.putString("wrong " + name + " " + x + "," + y, (data[at] & 255) + "," + (data[at + 1] & 255) + "," + (data[at + 2] & 255) + " not " + r + "," + g + "," + b);
                return;
            }
    }

    private void format(String name, int internal, int format, int type, int bytes) {
        test("texture-" + name, () -> {
            program(QUAD, SAMPLE);
            texture(GL_NEAREST);
            glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
            var data = random(32 * 32 * bytes, 7);
            if (type == GL_HALF_FLOAT) for (int i = 1; i < data.capacity(); i += 2) data.put(i, (byte) (data.get(i) & 0x3b));   // 0 to 1, no NaN
            glTexImage2D(GL_TEXTURE_2D, 0, internal, 32, 32, 0, format, type, data);
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        });
    }

    private void compressed(String name, int format, int bytes, ByteBuffer data) {
        test("texture-" + name, () -> {
            program(QUAD, SAMPLE);
            texture(GL_NEAREST);
            glCompressedTexImage2D(GL_TEXTURE_2D, 0, format, 32, 32, 0, 64 * bytes, data);
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        });
    }

    private void pictures() {
        var d = test("triangle", () -> {
            program("layout(location = 0) in vec2 p;\nlayout(location = 1) in vec3 c;\nout vec3 v;\nvoid main() { v = c; gl_Position = vec4(p, 0.0, 1.0); }",
                    "in vec3 v;\nvoid main() { color = vec4(v, 1.0); }");
            var data = floats(-.9f, -.9f, 1, 0, 0, .9f, -.9f, 0, 1, 0, 0, .9f, 0, 0, 1);
            glVertexAttribPointer(0, 2, GL_FLOAT, false, 20, data.position(0));
            glVertexAttribPointer(1, 3, GL_FLOAT, false, 20, data.position(2));
            glEnableVertexAttribArray(0);
            glEnableVertexAttribArray(1);
            glDrawArrays(GL_TRIANGLES, 0, 3);
        });
        expect("triangle", d, 1, 126, 26, 51, 77);

        format("rgba8", GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, 4);
        format("rgb8", GL_RGB8, GL_RGB, GL_UNSIGNED_BYTE, 3);
        format("srgb8a8", GL_SRGB8_ALPHA8, GL_RGBA, GL_UNSIGNED_BYTE, 4);
        format("rgb565", GL_RGB565, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, 2);
        format("rgba4", GL_RGBA4, GL_RGBA, GL_UNSIGNED_SHORT_4_4_4_4, 2);
        format("rgb5a1", GL_RGB5_A1, GL_RGBA, GL_UNSIGNED_SHORT_5_5_5_1, 2);
        format("rgb10a2", GL_RGB10_A2, GL_RGBA, GL_UNSIGNED_INT_2_10_10_10_REV, 4);
        format("r8", GL_R8, GL_RED, GL_UNSIGNED_BYTE, 1);
        format("rg8", GL_RG8, GL_RG, GL_UNSIGNED_BYTE, 2);
        format("rgba16f", GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, 8);
        format("luminance", GL_LUMINANCE, GL_LUMINANCE, GL_UNSIGNED_BYTE, 1);
        format("alpha", GL_ALPHA, GL_ALPHA, GL_UNSIGNED_BYTE, 1);
        compressed("etc2-rgb8", GL_COMPRESSED_RGB8_ETC2, 8, random(64 * 8, 1));
        compressed("etc2-rgba8", GL_COMPRESSED_RGBA8_ETC2_EAC, 16, random(64 * 16, 2));
        compressed("etc2-rgb8a1", GL_COMPRESSED_RGB8_PUNCHTHROUGH_ALPHA1_ETC2, 8, random(64 * 8, 3));
        compressed("eac-r11", GL_COMPRESSED_R11_EAC, 8, random(64 * 8, 4));
        if (glGetString(GL_EXTENSIONS).contains("GL_KHR_texture_compression_astc_ldr")) {
            var astc = random(64 * 16, 5);   // blocks of one colour each
            for (int i = 0; i < 64; i++) for (int j = 0; j < 8; j++) astc.put(i * 16 + j, (byte) (j == 0 ? 0xfc : j == 1 ? 0xfd : 0xff));
            compressed("astc4x4", 0x93b0, 16, astc);
        }

        test("linear", () -> {
            program(QUAD, SAMPLE);
            texture(GL_LINEAR);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 8, 8, 0, GL_RGBA, GL_UNSIGNED_BYTE, random(256, 8));
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        });
        test("mipmap", () -> {
            program(QUAD, "uniform sampler2D t;\nin vec2 at;\nvoid main() { color = textureLod(t, at, floor(at.x * 5.0)); }");
            texture(GL_LINEAR_MIPMAP_LINEAR);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 64, 64, 0, GL_RGBA, GL_UNSIGNED_BYTE, random(64 * 64 * 4, 9));
            glGenerateMipmap(GL_TEXTURE_2D);
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        });
        d = test("fbo", () -> {
            int t = texture(GL_NEAREST);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, N, N, 0, GL_RGBA, GL_UNSIGNED_BYTE, null);
            frame(t);
            if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) throw new IllegalStateException("incomplete");
            program(QUAD, "in vec2 at;\nvoid main() { color = vec4(at.x < 0.5 ? 1.0 : 0.0, at.y < 0.5 ? 1.0 : 0.0, 0.5, 1.0); }");
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
            program(QUAD, SAMPLE);
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        });
        expect("fbo", d, 10, 10, 255, 255, 128);
        expect("fbo", d, 100, 100, 0, 0, 128);
        d = test("msaa", () -> {
            var b = new int[1];
            glGenRenderbuffers(1, b, 0);
            glBindRenderbuffer(GL_RENDERBUFFER, b[0]);
            glRenderbufferStorageMultisample(GL_RENDERBUFFER, 4, GL_RGBA8, N, N);
            int f = frame(0);
            glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, b[0]);
            if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) throw new IllegalStateException("incomplete");
            glClearColor(0, 0, 0, 1);
            glClear(GL_COLOR_BUFFER_BIT);
            program("void main() { gl_Position = vec4(gl_VertexID == 1 ? 3.0 : -1.0, gl_VertexID == 2 ? 2.7 : -1.0, 0.0, 1.0); }", "void main() { color = vec4(1.0); }");
            glDrawArrays(GL_TRIANGLES, 0, 3);
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
            glBlitFramebuffer(0, 0, N, N, 0, 0, N, N, GL_COLOR_BUFFER_BIT, GL_NEAREST);
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
        });
        expect("msaa", d, 5, 5, 255, 255, 255);
        d = test("blend", () -> {
            program(QUAD, "uniform vec4 c;\nvoid main() { color = c; }");
            var p = new int[1];
            glGetIntegerv(GL_CURRENT_PROGRAM, p, 0);
            int c = glGetUniformLocation(p[0], "c");
            glUniform4f(c, 1, 0, 0, 1);
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
            glEnable(GL_BLEND);
            glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            glUniform4f(c, 0, 0, 1, .25f);
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        });
        expect("blend", d, 64, 64, 191, 0, 64);
        d = test("depth", () -> {
            int p = program("uniform float z;\nvoid main() { gl_Position = vec4(vec2(gl_VertexID & 1, gl_VertexID >> 1) * 2.0 - 1.0, z, 1.0); }", "uniform vec4 c;\nvoid main() { color = c; }");
            glEnable(GL_DEPTH_TEST);
            glDepthFunc(GL_LESS);
            glUniform1f(glGetUniformLocation(p, "z"), -.5f);
            glUniform4f(glGetUniformLocation(p, "c"), 0, 1, 0, 1);
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
            glUniform1f(glGetUniformLocation(p, "z"), .5f);
            glUniform4f(glGetUniformLocation(p, "c"), 1, 0, 0, 1);
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        });
        expect("depth", d, 64, 64, 0, 255, 0);
        d = test("instances", () -> {
            program("layout(location = 0) in vec4 c;\nout vec4 v;\nvoid main() { v = c; vec2 p = vec2(gl_VertexID & 1, gl_VertexID >> 1) * 0.5;\n"
                    + "p += vec2(gl_InstanceID & 3, gl_InstanceID >> 2) * 0.5 - 1.0; gl_Position = vec4(p, 0.0, 1.0); }", "in vec4 v;\nvoid main() { color = v; }");
            var b = new int[1];
            glGenBuffers(1, b, 0);
            glBindBuffer(GL_ARRAY_BUFFER, b[0]);
            var c = new float[64];
            for (int i = 0; i < 64; i++) c[i] = i % 4 == 3 ? 1 : (i * 37 % 16) / 15f;
            glBufferData(GL_ARRAY_BUFFER, 256, floats(c), GL_STATIC_DRAW);
            glVertexAttribPointer(0, 4, GL_FLOAT, false, 0, 0);
            glVertexAttribDivisor(0, 1);
            glEnableVertexAttribArray(0);
            glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, 16);
        });
        expect("instances", d, 8, 8, 0, 85, 170);
        d = test("ubo", () -> {
            int p = program(QUAD, "layout(std140) uniform Block { vec4 a[4]; };\nin vec2 at;\nvoid main() { color = a[int(at.x * 4.0) & 3]; }");
            var b = new int[1];
            glGenBuffers(1, b, 0);
            glBindBufferBase(GL_UNIFORM_BUFFER, 0, b[0]);
            glBufferData(GL_UNIFORM_BUFFER, 64, floats(1, 0, 0, 1, 0, 1, 0, 1, 0, 0, 1, 1, 1, 1, 0, 1), GL_DYNAMIC_DRAW);
            glUniformBlockBinding(p, glGetUniformBlockIndex(p, "Block"), 0);
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        });
        expect("ubo", d, 48, 64, 0, 255, 0);
        expect("ubo", d, 120, 64, 255, 255, 0);
        test("pbo", () -> {   // reads the picture into a buffer, maps it and draws the bytes that the map shows
            program(QUAD, "in vec2 at;\nvoid main() { color = vec4(at, 0.25, 1.0); }");
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
            var b = new int[1];
            glGenBuffers(1, b, 0);
            glBindBuffer(GL_PIXEL_PACK_BUFFER, b[0]);
            glBufferData(GL_PIXEL_PACK_BUFFER, N * N * 4, null, GL_STREAM_READ);
            glReadPixels(0, 0, N, N, GL_RGBA, GL_UNSIGNED_BYTE, 0);
            var map = (ByteBuffer) glMapBufferRange(GL_PIXEL_PACK_BUFFER, 0, N * N * 4, GL_MAP_READ_BIT);
            var copy = ByteBuffer.allocateDirect(N * N * 4);
            copy.put(map).rewind();
            glUnmapBuffer(GL_PIXEL_PACK_BUFFER);
            glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
            glClear(GL_COLOR_BUFFER_BIT);
            program(QUAD, SAMPLE);
            texture(GL_NEAREST);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, N, N, 0, GL_RGBA, GL_UNSIGNED_BYTE, copy);
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        });
    }

    record Frame(int number, int texture, int kind, long glSync, android.opengl.EGLSync eglSync, android.hardware.SyncFence fence) { }

    private volatile String wrong;

    static float part(int n, int shift) { return (n >> shift & 255) / 255f; }

    private void fences(EGLContext main) throws Exception {
        var free = new ArrayBlockingQueue<Integer>(3);
        var ready = new ArrayBlockingQueue<Frame>(3);
        int native_ = EGL14.eglQueryString(display, EGL14.EGL_EXTENSIONS).contains("EGL_ANDROID_native_fence_sync") ? 3 : 2;
        for (int i = 0; i < 3; i++) {
            free.add(texture(GL_NEAREST));
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 512, 512, 0, GL_RGBA, GL_UNSIGNED_BYTE, null);
        }
        glFinish();
        long until = System.nanoTime() + secs * 1_000_000_000L;
        var counts = new int[4];
        var reader = new Thread(() -> {
            try {
                context(main);
                int f = frame(0);
                var p = ByteBuffer.allocateDirect(4);
                for (int next = 1;; next++) {
                    var got = ready.poll(20, TimeUnit.SECONDS);
                    if (got == null) { wrong = "no frame in 20 s after " + next; return; }
                    if (got.number < 0) return;
                    if (got.number != next) { wrong = "frame " + got.number + " instead of " + next; return; }
                    if (got.kind == 0) {
                        int r = glClientWaitSync(got.glSync, GL_SYNC_FLUSH_COMMANDS_BIT, 5_000_000_000L);
                        if (r != GL_ALREADY_SIGNALED && r != GL_CONDITION_SATISFIED) { wrong = "glClientWaitSync 0x" + Integer.toHexString(r) + " at " + next; return; }
                        glDeleteSync(got.glSync);
                    } else if (got.kind == 1) {
                        int r = EGL15.eglClientWaitSync(display, got.eglSync, EGL15.EGL_SYNC_FLUSH_COMMANDS_BIT, 5_000_000_000L);
                        if (r != EGL15.EGL_CONDITION_SATISFIED) { wrong = "eglClientWaitSync 0x" + Integer.toHexString(r) + " at " + next; return; }
                        EGL15.eglDestroySync(display, got.eglSync);
                    } else {
                        if (!got.fence.await(Duration.ofSeconds(5))) { wrong = "the native fence is not signalled in 5 s at " + next; return; }
                        got.fence.close();
                    }
                    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, got.texture, 0);
                    for (int i = 0; i < 4; i++) {
                        p.rewind();
                        glReadPixels(i % 2 * 511, i / 2 * 511, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, p);
                        int seen = (p.get(0) & 255) | (p.get(1) & 255) << 8 | (p.get(2) & 255) << 16;
                        if (seen != (next & 0xffffff)) { wrong = "corner " + i + " of frame " + next + " shows " + seen + ", fence kind " + got.kind; return; }
                    }
                    counts[got.kind]++;
                    free.put(got.texture);
                }
            } catch (Exception e) {
                wrong = e.toString();
            }
        });
        reader.start();
        int f = frame(0);
        glViewport(0, 0, 512, 512);
        int p = program(QUAD, "uniform vec3 c;\nin vec2 at;\nvoid main() { float s = 0.0; for (int i = 0; i < 64; i++) s += sin(at.x * float(i)); color = vec4(c + s * 1e-9, 1.0); }");
        int n = 0;
        while (System.nanoTime() < until && wrong == null) {
            var t = free.poll(20, TimeUnit.SECONDS);
            if (t == null) { if (wrong == null) wrong = "no texture came back in 20 s after " + n; break; }
            n++;
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t, 0);
            glUniform3f(glGetUniformLocation(p, "c"), 1, 1, 1);
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
            glUniform3f(glGetUniformLocation(p, "c"), part(n, 0), part(n, 8), part(n, 16));
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
            int kind = n % native_;
            Frame made;
            if (kind == 0) {
                made = new Frame(n, t, 0, glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0), null, null);
            } else if (kind == 1) {
                made = new Frame(n, t, 1, 0, EGL15.eglCreateSync(display, EGL15.EGL_SYNC_FENCE, new long[] {EGL14.EGL_NONE}, 0), null);
            } else {
                var sync = EGL15.eglCreateSync(display, EGLExt.EGL_SYNC_NATIVE_FENCE_ANDROID, new long[] {EGL14.EGL_NONE}, 0);
                glFlush();
                made = new Frame(n, t, 2, 0, null, EGLExt.eglDupNativeFenceFDANDROID(display, sync));
                EGL15.eglDestroySync(display, sync);
            }
            glFlush();
            ready.put(made);
        }
        ready.offer(new Frame(-1, 0, 0, 0, null, null), 30, TimeUnit.SECONDS);
        reader.join(40_000);
        out.putString("fence", (wrong == null ? "right" : "WRONG: " + wrong) + "; frames with glFenceSync " + counts[0] + ", EGL fence " + counts[1]
                + ", native fence " + counts[2] + " in " + secs + " s");
        if (wrong != null) bad++;
    }

    @Override public void onStart() {
        try {
            dir = new File(getTargetContext().getFilesDir(), "gl");
            dir.mkdirs();
            for (var old : dir.listFiles()) old.delete();
            display = EGL14.eglGetDisplay(EGL14.EGL_DEFAULT_DISPLAY);
            var v = new int[2];
            EGL14.eglInitialize(display, v, 0, v, 1);
            var configs = new EGLConfig[1];
            var n = new int[1];
            EGL14.eglChooseConfig(display, new int[] {EGL14.EGL_RENDERABLE_TYPE, EGLExt.EGL_OPENGL_ES3_BIT_KHR, EGL14.EGL_SURFACE_TYPE, EGL14.EGL_PBUFFER_BIT,
                    EGL14.EGL_RED_SIZE, 8, EGL14.EGL_GREEN_SIZE, 8, EGL14.EGL_BLUE_SIZE, 8, EGL14.EGL_ALPHA_SIZE, 8, EGL14.EGL_DEPTH_SIZE, 16, EGL14.EGL_NONE}, 0, configs, 0, 1, n, 0);
            config = configs[0];
            var all = new int[1];
            EGL14.eglGetConfigs(display, null, 0, 0, all, 0);
            var main = context(EGL14.EGL_NO_CONTEXT);
            out.putString("renderer", glGetString(GL_RENDERER));
            out.putString("version", glGetString(GL_VERSION));
            out.putString("egl", v[0] + "." + v[1] + ", " + all[0] + " configs, " + EGL14.eglQueryString(display, EGL14.EGL_EXTENSIONS));
            var extensions = glGetString(GL_EXTENSIONS).trim().split(" +");
            out.putString("extensions", extensions.length + ": " + String.join(" ", extensions));
            var limits = new StringBuilder();
            int[] names = {GL_MAX_TEXTURE_SIZE, GL_MAX_SAMPLES, GL_MAX_DRAW_BUFFERS, GL_MAX_UNIFORM_BLOCK_SIZE, GL_MAX_VERTEX_ATTRIBS};
            for (int name : names) { var x = new int[1]; glGetIntegerv(name, x, 0); limits.append(x[0]).append(' '); }
            out.putString("limits", "texture, samples, draw buffers, uniform block, attributes: " + limits);
            if (secs > 0) fences(main); else pictures();
        } catch (Exception e) {
            bad++;
            out.putString("error", e.toString());
        }
        out.putInt("bad", bad);
        finish(bad == 0 ? Activity.RESULT_OK : Activity.RESULT_CANCELED, out);
    }
}

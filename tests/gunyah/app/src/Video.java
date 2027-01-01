package dev.erhai.check;

import android.app.Activity;
import android.media.MediaCodec;
import android.media.MediaCodecInfo;
import android.media.MediaExtractor;
import android.media.MediaFormat;
import android.media.MediaMuxer;
import android.media.MediaPlayer;
import android.os.Bundle;
import android.util.Log;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import java.io.File;

/** Encodes ten seconds of H.264 here, decodes them and compares every frame's brightness, then plays them in a loop. Log tag ErhaiVideo. */
public class Video extends Activity {
    static final int W = 640, H = 360, FRAMES = 300;

    static int brightness(int n) { return 40 + n * 7 % 170; }

    private static void encode(File file) throws Exception {
        var format = MediaFormat.createVideoFormat("video/avc", W, H);
        format.setInteger(MediaFormat.KEY_COLOR_FORMAT, MediaCodecInfo.CodecCapabilities.COLOR_FormatYUV420Flexible);
        format.setInteger(MediaFormat.KEY_BIT_RATE, 2_000_000);
        format.setInteger(MediaFormat.KEY_FRAME_RATE, 30);
        format.setInteger(MediaFormat.KEY_I_FRAME_INTERVAL, 1);
        var codec = MediaCodec.createEncoderByType("video/avc");
        codec.configure(format, null, null, MediaCodec.CONFIGURE_FLAG_ENCODE);
        codec.start();
        var muxer = new MediaMuxer(file.getPath(), MediaMuxer.OutputFormat.MUXER_OUTPUT_MPEG_4);
        var info = new MediaCodec.BufferInfo();
        int sent = 0, track = -1;
        for (;;) {
            int in = sent <= FRAMES ? codec.dequeueInputBuffer(10000) : -1;
            if (in >= 0 && sent < FRAMES) {
                var image = codec.getInputImage(in);
                for (int p = 0; p < 3; p++) {
                    var plane = image.getPlanes()[p];
                    var b = plane.getBuffer();
                    int w = p == 0 ? W : W / 2, h = p == 0 ? H : H / 2;
                    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++)
                        b.put(y * plane.getRowStride() + x * plane.getPixelStride(), (byte) (p > 0 ? 128 + (x - w / 2) * (p == 1 ? 60 : -60) / w : x > sent * 2 && x < sent * 2 + 30 ? 235 : brightness(sent)));
                }
                codec.queueInputBuffer(in, 0, W * H * 3 / 2, sent++ * 1_000_000L / 30, 0);
            } else if (in >= 0) {
                codec.queueInputBuffer(in, 0, 0, sent++ * 1_000_000L / 30, MediaCodec.BUFFER_FLAG_END_OF_STREAM);
            }
            int got = codec.dequeueOutputBuffer(info, 10000);
            if (got == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED) { track = muxer.addTrack(codec.getOutputFormat()); muxer.start(); }
            if (got < 0) continue;
            if ((info.flags & MediaCodec.BUFFER_FLAG_CODEC_CONFIG) == 0 && info.size > 0) muxer.writeSampleData(track, codec.getOutputBuffer(got), info);
            codec.releaseOutputBuffer(got, false);
            if ((info.flags & MediaCodec.BUFFER_FLAG_END_OF_STREAM) != 0) break;
        }
        muxer.stop();
        muxer.release();
        codec.release();
    }

    private static String decode(File file) throws Exception {
        var extractor = new MediaExtractor();
        extractor.setDataSource(file.getPath());
        extractor.selectTrack(0);
        var codec = MediaCodec.createDecoderByType("video/avc");
        codec.configure(extractor.getTrackFormat(0), null, null, 0);
        codec.start();
        var info = new MediaCodec.BufferInfo();
        boolean ended = false;
        int n = 0, wrong = 0, most = 0;
        long from = System.nanoTime();
        for (;;) {
            int in = ended ? -1 : codec.dequeueInputBuffer(10000);
            if (in >= 0) {
                int size = extractor.readSampleData(codec.getInputBuffer(in), 0);
                ended = size < 0;
                codec.queueInputBuffer(in, 0, Math.max(size, 0), Math.max(extractor.getSampleTime(), 0), ended ? MediaCodec.BUFFER_FLAG_END_OF_STREAM : 0);
                extractor.advance();
            }
            int got = codec.dequeueOutputBuffer(info, 10000);
            if (got < 0) continue;
            if (info.size > 0) {
                var plane = codec.getOutputImage(got).getPlanes()[0];
                int seen = plane.getBuffer().get(340 * plane.getRowStride() + (n < 200 ? 630 : 10)) & 255, off = Math.abs(seen - brightness(n));
                most = Math.max(most, off);
                if (off > 12) wrong++;
                n++;
            }
            codec.releaseOutputBuffer(got, false);
            if ((info.flags & MediaCodec.BUFFER_FLAG_END_OF_STREAM) != 0) break;
        }
        var name = codec.getName();
        codec.release();
        return String.format("%s: %d frames decoded in %.1f s, %d wrong, off by %d at most", name, n, (System.nanoTime() - from) / 1e9, wrong, most);
    }

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        var view = new SurfaceView(this);
        setContentView(view);
        var file = new File(getFilesDir(), "video.mp4");
        view.getHolder().addCallback(new SurfaceHolder.Callback() {
            @Override public void surfaceCreated(SurfaceHolder holder) {
                new Thread(() -> {
                    try {
                        encode(file);
                        Log.i("ErhaiVideo", decode(file));
                        var player = new MediaPlayer();
                        player.setDataSource(file.getPath());
                        player.setDisplay(holder);
                        player.setLooping(true);
                        player.prepare();
                        player.start();
                        Thread.sleep(8000);
                        Log.i("ErhaiVideo", "plays at " + player.getCurrentPosition() + " ms after 8 s; frames " + player.getMetrics().getInt(MediaPlayer.MetricsConstants.FRAMES, -1)
                                + ", dropped " + player.getMetrics().getInt(MediaPlayer.MetricsConstants.FRAMES_DROPPED, -1));
                    } catch (Exception e) {
                        Log.e("ErhaiVideo", "FAILED", e);
                    }
                }).start();
            }
            @Override public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) { }
            @Override public void surfaceDestroyed(SurfaceHolder holder) { }
        });
    }
}

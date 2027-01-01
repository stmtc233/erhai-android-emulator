package dev.erhai.check;

import android.app.Activity;
import android.app.Instrumentation;
import android.content.Intent;
import android.os.Bundle;
import java.io.File;
import java.nio.file.Files;
import java.security.MessageDigest;
import java.util.Arrays;
import java.util.Random;
import java.util.concurrent.Callable;
import java.util.concurrent.Executors;

/** am instrument -w dev.erhai.check/.Check: starts the activity, writes and reads a file, and times SHA-256 on 1 and on all cores. */
public class Check extends Instrumentation {
    @Override public void onCreate(Bundle arguments) {
        super.onCreate(arguments);
        start();
    }

    private static double sha(int threads) throws Exception {
        var pool = Executors.newFixedThreadPool(threads);
        Callable<Void> job = () -> {
            var data = new byte[1 << 20];
            var digest = MessageDigest.getInstance("SHA-256");
            for (int i = 0; i < 256; i++) digest.update(data);
            digest.digest();
            return null;
        };
        long from = System.nanoTime();
        for (var done : pool.invokeAll(java.util.Collections.nCopies(threads, job))) done.get();
        pool.shutdown();
        return threads * 256 / ((System.nanoTime() - from) / 1e9);
    }

    @Override public void onStart() {
        var out = new Bundle();
        int result = Activity.RESULT_CANCELED;
        try {
            var activity = startActivitySync(new Intent(getTargetContext(), Main.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
            waitForIdleSync();
            out.putInt("starts", Main.starts);
            out.putBoolean("window", activity.getWindow().getDecorView().isAttachedToWindow());
            var data = new byte[32 << 20];
            new Random(1).nextBytes(data);
            var file = new File(getTargetContext().getFilesDir(), "data").toPath();
            Files.write(file, data);
            out.putBoolean("file", Arrays.equals(data, Files.readAllBytes(file)));
            out.putString("sha256_mib_s", String.format("1 thread %.0f, %d threads %.0f", sha(1), Runtime.getRuntime().availableProcessors(), sha(Runtime.getRuntime().availableProcessors())));
            if (out.getBoolean("file") && out.getBoolean("window")) result = Activity.RESULT_OK;
        } catch (Exception e) {
            out.putString("error", e.toString());
        }
        finish(result, out);
    }
}

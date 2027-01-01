package dev.erhai.check;

import android.app.Activity;
import android.os.Bundle;
import android.widget.ArrayAdapter;
import android.widget.ListView;

/** A long list to scroll, and a count of its starts, which must outlive a restart of the emulator. */
public class Main extends Activity {
    static int starts;

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        var kept = getSharedPreferences("kept", MODE_PRIVATE);
        starts = kept.getInt("starts", 0) + 1;
        kept.edit().putInt("starts", starts).commit();
        var lines = new String[1000];
        for (int i = 0; i < lines.length; i++) lines[i] = "line " + i + ", start " + starts;
        var list = new ListView(this);
        list.setFitsSystemWindows(true);
        list.setAdapter(new ArrayAdapter<>(this, android.R.layout.simple_list_item_1, lines));
        setContentView(list);
    }
}

package org.libsdl.app;

import android.app.Activity;
import android.os.Bundle;
import android.widget.ScrollView;
import android.widget.TextView;

// What the game has to say when it can't start (no ROM, most often), as an ordinary panel.
public class Notice extends Activity {
    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        setTitle(getIntent().getStringExtra("title"));
        TextView t = new TextView(this);
        t.setText(getIntent().getStringExtra("text")); t.setTextSize(22); t.setPadding(48, 48, 48, 48); t.setTextColor(0xFFFFFFFF); t.setBackgroundColor(0xFF202020);
        ScrollView s = new ScrollView(this); s.setFillViewport(true); s.addView(t); setContentView(s);
    }
}

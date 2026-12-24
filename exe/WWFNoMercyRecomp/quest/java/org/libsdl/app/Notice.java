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
        android.widget.LinearLayout all = new android.widget.LinearLayout(this); all.setOrientation(android.widget.LinearLayout.VERTICAL); all.setBackgroundColor(0xFF202020); all.addView(t);
        if (("" + t.getText()).contains("ROM")) {      // (the wrong ROM: another can be chosen)
            android.widget.Button b = new android.widget.Button(this); b.setText("Choose another file"); b.setTextSize(20); b.setAllCaps(false); all.addView(b);
            b.setOnClickListener(new android.view.View.OnClickListener() { public void onClick(android.view.View v) { startActivity(new android.content.Intent(Notice.this, RomSetup.class)); finish(); } });
        }
        ScrollView s = new ScrollView(this); s.setFillViewport(true); s.addView(all); setContentView(s);
    }
}

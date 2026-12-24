package org.libsdl.app;

import android.app.Activity;
import android.content.Intent;
import android.net.Uri;
import android.os.Bundle;
import android.view.View;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.security.MessageDigest;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

// The first start, before there is a ROM: an ordinary panel where the player picks his own file. It is checked by its contents
// (SHA-1 in .z64 order, as src/romimport/ri_roms.cpp does) and copied into the game's roms folder. The file picked is only read.
public class RomSetup extends Activity {
    private static final String[][] KNOWN = {      // (SHA-1, name, the file it is kept as)
        { "91cee3d096f4a76644d8b35b9aead6448909abd1", "WWF No Mercy (USA) (Rev 1)", "nomercy.z64" },
        { "e1711a2511394b9357b5f1ac8ca5cc17bd674836", "WCW/nWo Revenge (USA)", "revenge.z64" },
        { "442d417a52ed672ca1a47e7261a5414debb1e27a", "WWF WrestleMania 2000 (USA)", "wm2000.z64" },
    };
    private static final String V10 = "3566d9b5723291937582453ad0453ce517cfc358";      // (No Mercy's first USA release)
    private static final int MOST = 64 << 20;
    private TextView say;
    private Button pick, play;

    // Is there a ROM to start with? (the places main.cpp's standalone_select_rom looks in; it checks the version itself)
    static boolean ready(File home) {
        for (File folder : new File[] { new File(home, "roms"), home }) {
            File[] files = folder.listFiles(); if (files == null) continue;
            for (File f : files) { String n = f.getName().toLowerCase(java.util.Locale.ROOT); if ((n.endsWith(".z64") || n.endsWith(".n64") || n.endsWith(".v64")) && f.length() == 32 << 20 && f.canRead() && !other(n)) return true; }
        }
        return false;
    }
    private static boolean other(String name) { return name.equals(KNOWN[1][2]) || name.equals(KNOWN[2][2]); }

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        setTitle("Ultimate No Mercy XR");
        LinearLayout all = new LinearLayout(this); all.setOrientation(LinearLayout.VERTICAL); all.setPadding(56, 48, 56, 48); all.setBackgroundColor(0xFF14182A);
        text(all, "Choose your game file", 30);
        text(all, "Ultimate No Mercy XR needs your own copy of WWF No Mercy (USA) (Rev 1) for the Nintendo 64. No game is included.\n\n"
            + "Copy the ROM into your headset's Download folder first, over USB. It can be a .z64, .n64, .v64 or a .zip with one of those inside.\n\n"
            + "Optional: choose WCW/nWo Revenge (USA) or WWF WrestleMania 2000 (USA) too, for more wrestlers and arenas.", 18);
        say = text(all, "", 20); say.setTextColor(0xFF7FD4FF);
        pick = button(all, "Choose a file"); play = button(all, "Play");
        pick.setOnClickListener(new View.OnClickListener() { public void onClick(View v) { choose(); } });
        play.setOnClickListener(new View.OnClickListener() { public void onClick(View v) { play(); } });
        ScrollView s = new ScrollView(this); s.setFillViewport(true); s.addView(all); setContentView(s);
        play.setEnabled(ready(getExternalFilesDir(null)));
    }
    private TextView text(LinearLayout to, String what, int size) { TextView t = new TextView(this); t.setText(what); t.setTextSize(size); t.setTextColor(0xFFFFFFFF); t.setPadding(0, 0, 0, 28); to.addView(t); return t; }
    private Button button(LinearLayout to, String what) { Button b = new Button(this); b.setText(what); b.setTextSize(20); b.setAllCaps(false); b.setMinimumHeight(110); to.addView(b); return b; }

    private void choose() {
        // (it opens in Download: the Quest's side menu is icons without words)
        Uri download = android.provider.DocumentsContract.buildDocumentUri("com.android.externalstorage.documents", "primary:" + android.os.Environment.DIRECTORY_DOWNLOADS);
        try { startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*").putExtra(android.provider.DocumentsContract.EXTRA_INITIAL_URI, download), 1); }
        catch (android.content.ActivityNotFoundException e) { say.setText("This headset has no file picker. Copy the ROM over USB into:\n" + new File(getExternalFilesDir(null), "roms")); }
    }
    private void play() {      // (as the headset's library starts it)
        startActivity(new Intent(Intent.ACTION_MAIN).setClass(this, SDLActivity.class).addCategory("com.oculus.intent.category.VR").addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
        finishAndRemoveTask();
    }

    @Override protected void onActivityResult(int code, int result, Intent data) {
        if (result != RESULT_OK || data == null || data.getData() == null) return;
        final Uri from = data.getData(); final File home = getExternalFilesDir(null);
        pick.setEnabled(false); play.setEnabled(false); say.setText("Checking the file...");
        new Thread(new Runnable() { public void run() {
            String s;
            try { s = take(from, home); } catch (Exception | OutOfMemoryError e) { android.util.Log.e("UNM", "the ROM", e); s = "That file couldn't be read. Try copying it to the headset again."; }
            final String said = s;
            runOnUiThread(new Runnable() { public void run() { say.setText(said); pick.setEnabled(true); play.setEnabled(ready(home)); } });
        } }).start();
    }
    private String take(Uri from, File home) throws Exception {
        byte[] b; try (InputStream in = getContentResolver().openInputStream(from)) { b = read(in); }
        if (b != null && b.length > 4 && b[0] == 'P' && b[1] == 'K') b = unzip(b);
        if (b == null || b.length < 4096 || !order(b)) return "That file isn't a Nintendo 64 game. Choose your WWF No Mercy ROM.";
        StringBuilder sum = new StringBuilder(); for (byte x : MessageDigest.getInstance("SHA-1").digest(b)) sum.append(String.format("%02x", x));
        for (String[] k : KNOWN) if (k[0].contentEquals(sum)) {
            File roms = new File(home, "roms"), part = new File(roms, k[2] + ".part"), to = new File(roms, k[2]); roms.mkdirs();
            try (FileOutputStream out = new FileOutputStream(part)) { out.write(b); } catch (IOException e) { part.delete(); return "The file couldn't be saved. Is the headset's storage full?"; }
            if (!part.renameTo(to)) { part.delete(); return "The file couldn't be saved."; }
            return k[1] + " is ready." + (k == KNOWN[0] ? " The first start takes a little longer." : ready(home) ? "" : " Now choose WWF No Mercy (USA) (Rev 1).");
        }
        return V10.contentEquals(sum) ? "This is an older version of WWF No Mercy that doesn't work here. You need the one called \"WWF No Mercy (USA) (Rev 1)\"." : "This is a different game, or a version that doesn't work here. You need \"WWF No Mercy (USA) (Rev 1)\", without any changes made to it.";
    }
    private static byte[] read(InputStream in) throws IOException {      // (null: too big to be one)
        java.io.ByteArrayOutputStream out = new java.io.ByteArrayOutputStream(33 << 20); byte[] b = new byte[1 << 16];
        for (int n; (n = in.read(b)) > 0; ) { if (out.size() + n > MOST) return null; out.write(b, 0, n); }
        return out.toByteArray();
    }
    private static byte[] unzip(byte[] zip) throws IOException {
        try (ZipInputStream in = new ZipInputStream(new java.io.ByteArrayInputStream(zip))) {
            for (ZipEntry e; (e = in.getNextEntry()) != null; ) { String n = e.getName().toLowerCase(java.util.Locale.ROOT); if (n.endsWith(".z64") || n.endsWith(".n64") || n.endsWith(".v64")) return read(in); }
        }
        return null;
    }
    // to .z64 order, whichever of the three the file is in
    private static boolean order(byte[] b) {
        int first = (b[0] & 255) << 24 | (b[1] & 255) << 16 | (b[2] & 255) << 8 | b[3] & 255;
        if (first == 0x80371240) return true;
        if (b.length % 4 != 0) return false;
        if (first == 0x37804012) { for (int i = 0; i < b.length; i += 2) { byte t = b[i]; b[i] = b[i + 1]; b[i + 1] = t; } return true; }
        if (first == 0x40123780) { for (int i = 0; i < b.length; i += 4) { byte t = b[i], u = b[i + 1]; b[i] = b[i + 3]; b[i + 3] = t; b[i + 1] = b[i + 2]; b[i + 2] = u; } return true; }
        return false;
    }
}

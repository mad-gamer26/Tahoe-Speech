package speech.tahoe;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Intent;
import android.net.Uri;
import android.os.*;
import android.speech.tts.TextToSpeech;
import android.view.*;
import android.widget.*;
import java.io.InputStream;
import java.util.*;

/** Choosing the voice, its settings, and adding Apple's files. Plain Android controls with labels, for screen readers. */
public class SettingsActivity extends Activity {
    private LinearLayout page; private TextToSpeech tts; private static volatile String working; private static SettingsActivity shown; private TextView progress;

    @Override protected void onCreate(Bundle b) { super.onCreate(b); Core.init(this); ScrollView s = new ScrollView(this); s.setFitsSystemWindows(true); page = new LinearLayout(this); page.setOrientation(LinearLayout.VERTICAL); int p = dp(16); page.setPadding(p, p, p, p); s.addView(page); setContentView(s); }
    @Override protected void onResume() { super.onResume(); shown = this; build(); }
    @Override protected void onPause() { super.onPause(); if (shown == this) shown = null; }
    @Override protected void onDestroy() { super.onDestroy(); if (tts != null) tts.shutdown(); }
    int dp(int n) { return Math.round(n * getResources().getDisplayMetrics().density); }

    private TextView text(String t) { TextView v = new TextView(this); v.setText(t); v.setTextSize(16); v.setPadding(0, dp(12), 0, dp(4)); page.addView(v); return v; }
    private Button button(String t, Runnable r) { Button v = new Button(this); v.setAllCaps(false); v.setText(t); v.setMinHeight(dp(48)); v.setOnClickListener(x -> r.run()); page.addView(v); return v; }
    interface Pick { void at(int i); }
    private void list(String label, List<String> names, int at, Pick p) {
        TextView t = text(label); Spinner s = new Spinner(this); s.setId(View.generateViewId()); t.setLabelFor(s.getId()); s.setMinimumHeight(dp(48));
        ArrayAdapter<String> a = new ArrayAdapter<>(this, android.R.layout.simple_spinner_item, names); a.setDropDownViewResource(android.R.layout.simple_spinner_dropdown_item); s.setAdapter(a); s.setSelection(at, false); page.addView(s);
        s.setOnItemSelectedListener(new AdapterView.OnItemSelectedListener() { int was = at; public void onItemSelected(AdapterView<?> x, View v, int i, long l) { if (i != was) { was = i; p.at(i); } } public void onNothingSelected(AdapterView<?> x) { } });
    }

    private void build() {
        page.removeAllViews();
        if (working != null) { TextView t = text(working); t.setAccessibilityLiveRegion(View.ACCESSIBILITY_LIVE_REGION_POLITE); progress = t; button("Cancel import", () -> Core.stop = true); getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON); return; }
        progress = null; getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        String m = Core.missing(Core.apple);
        if (m != null) {
            text(m.isEmpty() ? "Tahoe Speech needs Apple's speech files before it can speak. Import the file Tahoe.zip from this device, or from a link." : "Apple's files are not complete. Missing: " + m);
            button("Import Tahoe.zip", this::choose); button("Import from link", this::askLink); return;
        }
        String[] c = Core.chosen().split(" ", 3); Map<String, Map<String, List<String>>> all = Core.voices();
        List<String> fam = new ArrayList<>(all.keySet()), famNames = new ArrayList<>(); for (String f : fam) famNames.add(Core.FAMILY_NAMES[Core.family(f)]);
        list("Speech family", famNames, fam.indexOf(c[0]), i -> { Map<String, List<String>> x = all.get(fam.get(i)); String l = x.containsKey(c[1]) ? c[1] : x.containsKey("en-US") ? "en-US" : x.keySet().iterator().next(); set(fam.get(i), l, first(x.get(l), c[2])); });
        List<String> lang = new ArrayList<>(all.get(c[0]).keySet()), langNames = new ArrayList<>(); lang.sort(Comparator.comparing(Core::languageName)); for (String l : lang) langNames.add(Core.languageName(l));
        list("Language", langNames, lang.indexOf(c[1]), i -> set(c[0], lang.get(i), first(all.get(c[0]).get(lang.get(i)), c[2])));
        List<String> v = all.get(c[0]).get(c[1]), names = new ArrayList<>(); for (String n : v) names.add(Core.voiceName(n));
        list("Voice", names, v.indexOf(c[2]), i -> set(c[0], c[1], v.get(i)));
        button("Play a sample", this::sample);
        text("Speech rate and pitch are in Android's text-to-speech settings, or in your screen reader.");
        button("Android's text-to-speech settings", () -> { try { startActivity(new Intent("com.android.settings.TTS_SETTINGS")); } catch (Exception e) { text("This device does not offer that screen."); } });
        TextView h = text("Settings for " + Core.voiceName(c[2])); if (Build.VERSION.SDK_INT >= 28) h.setAccessibilityHeading(true); String voice = Core.chosen();
        for (Core.Setting s : Core.settings(voice)) {
            int now = Core.prefs.getInt(Core.key(voice, s.id), s.def);
            if (s.box()) { CheckBox b = new CheckBox(this); b.setText(s.name); b.setMinHeight(dp(48)); b.setChecked(now == 1); b.setOnCheckedChangeListener((x, on) -> Core.prefs.edit().putInt(Core.key(voice, s.id), on ? 1 : 0).apply()); page.addView(b); continue; }
            TextView t = text(s.name + ": " + now); t.setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_NO); SeekBar b = new SeekBar(this); b.setMin(s.min); b.setMax(s.max); b.setProgress(now); b.setKeyProgressIncrement(Math.max(1, (s.max - s.min) / 20)); b.setMinimumHeight(dp(48)); b.setContentDescription(s.name); if (Build.VERSION.SDK_INT >= 30) b.setStateDescription("" + now); page.addView(b);
            b.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() { public void onProgressChanged(SeekBar x, int n, boolean u) { t.setText(s.name + ": " + n); if (Build.VERSION.SDK_INT >= 30) x.setStateDescription("" + n); Core.prefs.edit().putInt(Core.key(voice, s.id), n).apply(); } public void onStartTrackingTouch(SeekBar x) { } public void onStopTrackingTouch(SeekBar x) { } });
        }
        button("Reset this voice's settings", () -> { android.content.SharedPreferences.Editor e = Core.prefs.edit(); for (Core.Setting s : Core.settings(voice)) e.remove(Core.key(voice, s.id)); e.apply(); build(); });
        button("Download voices", () -> startActivity(new Intent(this, DownloadsActivity.class)));
        button("Import another Tahoe.zip", this::choose); button("Import another from a link", this::askLink);
    }
    private static String first(List<String> l, String want) { return l.contains(want) ? want : l.contains("Samantha") ? "Samantha" : l.contains("Fred") ? "Fred" : l.contains("Reed") ? "Reed" : l.get(0); }
    private void set(String f, String l, String n) { Core.choose(f + " " + l + " " + n); page.post(this::build); }
    private void sample() {
        if (tts != null) tts.shutdown(); tts = new TextToSpeech(this, r -> { if (r != TextToSpeech.SUCCESS) return; String[] c = Core.chosen().split(" ", 3); for (android.speech.tts.Voice v : tts.getVoices()) if (v.getName().equals(Core.chosen())) tts.setVoice(v); tts.speak("Hello! My name is " + Core.voiceName(c[2]) + ".", TextToSpeech.QUEUE_FLUSH, null, "sample"); }, getPackageName());
    }
    private void choose() { startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*"), 1); }
    @Override protected void onActivityResult(int q, int r, Intent d) { if (q == 1 && r == RESULT_OK && d != null) importFrom(d.getData(), null); }
    private void askLink() {
        EditText e = new EditText(this); e.setSingleLine(); e.setMinHeight(dp(48)); e.setInputType(android.text.InputType.TYPE_CLASS_TEXT | android.text.InputType.TYPE_TEXT_VARIATION_URI); e.setHint("Link to the zip file"); e.setText(Core.prefs.getString("partLink", ""));
        new AlertDialog.Builder(this).setTitle("Import from link").setMessage("Enter a direct link to the zip file. Use only a link you trust.").setView(e).setNegativeButton("Cancel", null).setPositiveButton("Import", (x, w) -> { String l = e.getText().toString().trim(); if (l.matches("(?i)https?://.+")) importFrom(null, l); else new AlertDialog.Builder(this).setMessage("The link has to start with http:// or https://").setPositiveButton("OK", (y, v) -> askLink()).show(); }).show();
    }
    private void importFrom(Uri file, String link) {
        if (working != null) return; working = link == null ? "Importing. This takes a minute." : "Downloading"; Core.stop = false; Handler h = new Handler(Looper.getMainLooper()); android.content.ContentResolver cr = getContentResolver();
        new Thread(() -> { String e = null; long[] was = {-1};
            try {
                java.io.File part = link == null ? null : Core.download(link, n -> { if (n < 0 || n / 10 == was[0]) return; was[0] = n / 10; say(h, "Downloading, " + n + " percent"); });
                was[0] = 0; if (part != null) say(h, "Importing. This takes a minute.");
                try (InputStream i = part == null ? cr.openInputStream(file) : new java.io.FileInputStream(part)) { Core.importZip(i, n -> { if (n / 200000000 != was[0]) { was[0] = n / 200000000; say(h, "Importing, " + was[0] * 200 + " megabytes unpacked"); } }); }
                finally { if (part != null && !Core.stop) Core.forgetPart(); }
            } catch (Exception x) { android.util.Log.w(Core.TAG, "import", x); e = x.getMessage() == null ? x.toString() : x.getMessage(); }
            String done = e == null ? "Apple's files are in place." : e; h.post(() -> { working = null; if (shown != null) { shown.build(); new AlertDialog.Builder(shown).setMessage(done).setPositiveButton("OK", null).show(); } }); }).start();
        build();
    }
    private static void say(Handler h, String t) { h.post(() -> { if (working == null) return; working = t; if (shown != null && shown.progress != null) shown.progress.setText(t); }); }
}

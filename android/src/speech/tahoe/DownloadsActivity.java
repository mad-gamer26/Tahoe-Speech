package speech.tahoe;

import android.app.*;
import android.os.*;
import android.view.*;
import android.widget.*;
import java.util.*;

/** Apple's catalogue: every voice that can be downloaded, by speech family and language. */
public class DownloadsActivity extends Activity {
    private static final class Item { String id, family, lang, name, state; long size; }
    private static List<Item> items = new ArrayList<>(); private static String busy; private static String note = ""; private static boolean[] stop = {false}; private static DownloadsActivity shown; private static String lang = "en-US", kind = ""; // empty: all
    private static final String[] KINDS = {"", "macintalk", "siri", "vocalizer", "dictionary"}, KIND_NAMES = {"All", "MacinTalk", "Siri", "Vocalizer", "Pronunciation dictionaries"};
    private TextView status; private Button action; private Spinner what, where; private ListView list; private List<Item> now = new ArrayList<>(); private List<String> langs = new ArrayList<>();

    @Override protected void onCreate(Bundle b) {
        super.onCreate(b); Core.init(this); LinearLayout p = new LinearLayout(this); p.setOrientation(LinearLayout.VERTICAL); int d = Math.round(16 * getResources().getDisplayMetrics().density); p.setPadding(d, d, d, d); p.setFitsSystemWindows(true);
        status = new TextView(this); status.setTextSize(16); status.setAccessibilityLiveRegion(View.ACCESSIBILITY_LIVE_REGION_POLITE); p.addView(status);
        action = new Button(this); action.setAllCaps(false); action.setOnClickListener(v -> { if (busy != null) { stop[0] = true; } else load(true); }); p.addView(action);
        TextView f = new TextView(this); f.setText("Speech family"); p.addView(f); what = new Spinner(this); what.setId(View.generateViewId()); f.setLabelFor(what.getId()); what.setMinimumHeight(d * 3); p.addView(what);
        ArrayAdapter<String> k = new ArrayAdapter<>(this, android.R.layout.simple_spinner_item, KIND_NAMES); k.setDropDownViewResource(android.R.layout.simple_spinner_dropdown_item); what.setAdapter(k); what.setSelection(Arrays.asList(KINDS).indexOf(kind), false);
        what.setOnItemSelectedListener(new AdapterView.OnItemSelectedListener() { public void onItemSelected(AdapterView<?> a, View v, int i, long l) { if (!kind.equals(KINDS[i])) { kind = KINDS[i]; show(); list.setSelection(0); } } public void onNothingSelected(AdapterView<?> a) { } });
        TextView t = new TextView(this); t.setText("Language"); p.addView(t); where = new Spinner(this); where.setId(View.generateViewId()); where.setMinimumHeight(d * 3); t.setLabelFor(where.getId()); p.addView(where);
        where.setOnItemSelectedListener(new AdapterView.OnItemSelectedListener() { public void onItemSelected(AdapterView<?> a, View v, int i, long l) { if (!items.isEmpty() && !lang.equals(langs.get(i))) { lang = langs.get(i); show(); list.setSelection(0); } } public void onNothingSelected(AdapterView<?> a) { } });
        list = new ListView(this); p.addView(list, new LinearLayout.LayoutParams(-1, 0, 1)); list.setOnItemClickListener((a, v, i, l) -> pick(now.get(i))); setContentView(p);
        if (items.isEmpty() && busy == null) load(false);
    }
    @Override protected void onResume() { super.onResume(); shown = this; langs(); show(); }
    @Override protected void onPause() { super.onPause(); if (shown == this) shown = null; }
    private static void ui(Runnable r) { new Handler(Looper.getMainLooper()).post(r); }
    private static String size(long n) { return n < 1000000 ? "under 1 MB" : Math.round(n / 1e6) + " MB"; }

    private void langs() { TreeMap<String, String> m = new TreeMap<>(String.CASE_INSENSITIVE_ORDER); for (Item i : items) m.put(Core.languageName(i.lang), i.lang); langs = new ArrayList<>(m.values()); List<String> names = new ArrayList<>(m.keySet()); langs.add(0, ""); names.add(0, "All"); ArrayAdapter<String> a = new ArrayAdapter<>(this, android.R.layout.simple_spinner_item, names); a.setDropDownViewResource(android.R.layout.simple_spinner_dropdown_item); where.setAdapter(a); int k = langs.indexOf(lang); if (k < 0) k = 0; if (k > 0 || !items.isEmpty()) lang = langs.get(k); where.setSelection(k, false); }
    private void show() {
        action.setText(busy != null ? "Cancel" : "Check for new voices"); now = new ArrayList<>(); List<String> n = new ArrayList<>();
        for (Item i : items) if ((lang.isEmpty() || i.lang.equals(lang)) && (kind.isEmpty() || i.family.equals(kind))) { now.add(i); n.add(i.name + ", " + (lang.isEmpty() ? Core.languageName(i.lang) + ", " : "") + (i.family.equals("dictionary") ? "" : Core.FAMILY_NAMES[Core.family(i.family)] + ", ") + size(i.size) + (i.state.equals("available") ? "" : ", downloaded")); }
        status.setText(busy != null ? busy : now.isEmpty() && !items.isEmpty() ? (note + " Nothing of this kind for this language.").trim() : note);
        int at = list.getFirstVisiblePosition(); list.setAdapter(new ArrayAdapter<>(this, android.R.layout.simple_list_item_1, n)); list.setSelection(at);
    }
    private static void work(String what, String... args) {
        busy = what; note = ""; stop = new boolean[]{false}; boolean[] mine = stop; int[] said = {-1}; if (shown != null) shown.show();
        new Thread(() -> {
            String bad = null;
            try {
                for (String l : Core.run((k, a, b) -> { if (k.equals("progress") && b > 0) { int c = (int) (a * 10 / b) * 10; if (c == said[0]) return; said[0] = c; ui(() -> { if (busy != null) { busy = what + ": " + c + " percent"; if (shown != null) shown.status.setText(busy); } }); } }, mine, args)) if (l.startsWith("error") || l.startsWith("exit")) bad = l;
                List<Item> r = new ArrayList<>(); for (String l : Core.run((k, a, b) -> { }, mine, "catalog")) { String[] a = l.split("\t"); if (a.length < 7) continue;
                    Item i = new Item(); i.id = a[0]; i.family = a[1]; i.lang = a[2]; i.size = Long.parseLong(a[4]); i.state = a[6]; i.name = i.family.equals("dictionary") ? "Pronunciation dictionary" : Core.voiceName(i.id.split("\\.", 3)[2]); r.add(i); }
                if (!r.isEmpty()) { r.sort(Comparator.comparing((Item i) -> i.family.equals("dictionary")).thenComparing(i -> i.name, String.CASE_INSENSITIVE_ORDER)); items = r; } else if (bad == null) bad = "The list could not be loaded.";
            } catch (Exception e) { android.util.Log.w(Core.TAG, "catalogue", e); bad = "" + e.getMessage(); }
            Core.changed(); String end = mine[0] ? "Cancelled." : bad != null ? "That did not work. " + bad : what.startsWith("Getting") ? "" : what + ": done.";
            ui(() -> { busy = null; note = end; if (shown != null) { shown.langs(); shown.show(); } });
        }).start();
    }
    private void load(boolean fresh) { if (busy == null) { if (fresh) work("Getting the list of voices", "catalog", "new"); else work("Getting the list of voices", "catalog"); } }
    private void pick(Item i) {
        if (busy != null) return; boolean have = !i.state.equals("available");
        new AlertDialog.Builder(this).setTitle(i.name).setMessage(have ? "Remove this from the device?" : "Download " + size(i.size) + " from Apple?").setPositiveButton(have ? "Remove" : "Download", (d, w) -> work((have ? "Removing " : "Downloading ") + i.name, have ? "remove" : "download", i.id)).setNegativeButton("Cancel", null).show();
    }
}

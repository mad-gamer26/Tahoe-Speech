package speech.tahoe;

import android.content.Context;
import android.content.SharedPreferences;
import android.system.Os;
import android.util.Log;
import java.io.*;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.security.KeyStore;
import java.security.cert.CertificateFactory;
import java.util.*;
import java.util.zip.*;
import javax.net.ssl.*;
import org.json.*;

/** What the speech service and the settings share: files, the list of voices, settings and downloads. */
final class Core {
    static final String TAG = "TahoeSpeech";
    static final String[] FAMILIES = {"eloquence", "vocalizer", "macintalk", "siri"};
    static final String[] FAMILY_NAMES = {"Eloquence", "Vocalizer", "MacinTalk", "Siri"};
    private static final String DYLD = "System/Volumes/Preboot/Cryptexes/OS/System/Library/dyld/";
    private static final String[] NEEDED = {"usr/lib/dyld", "usr/share/icu", "System/Library/CoreServices/SystemVersion.plist", "System/Library/Components/CoreAudio.component",
        "System/Library/PrivateFrameworks/TextToSpeechKonaSupport.framework", "System/Library/PrivateFrameworks/TextToSpeechMauiSupport.framework"};
    static File dir, apple, store, guest; static String program; static SharedPreferences prefs; static JSONObject presets, builtIn;
    private static Map<String, Map<String, List<String>>> found; static volatile int generation; // changes when voices or Apple's files change

    static synchronized void init(Context any) {
        if (dir != null) return;
        Context c = any.getApplicationContext().createDeviceProtectedStorageContext(); // readable before the first unlock, so a screen reader can speak on the lock screen
        dir = c.getFilesDir(); apple = new File(dir, "Tahoe"); store = new File(dir, "TahoeVoices"); guest = new File(dir, "guest"); prefs = c.getSharedPreferences("tahoe", 0);
        program = c.getApplicationInfo().nativeLibraryDir + "/libtahoe.so"; store.mkdirs();
        try {
            JSONObject o = new JSONObject(new String(all(c.getAssets().open("voices.json")), StandardCharsets.UTF_8)); presets = o.getJSONObject("presets"); builtIn = o.getJSONObject("voices");
            long made = c.getPackageManager().getPackageInfo(c.getPackageName(), 0).lastUpdateTime;
            if (prefs.getLong("guest", 0) != made) {
                guest.mkdirs();
                for (String n : c.getAssets().list("guest")) { File t = new File(guest, n + ".new"); try (InputStream i = c.getAssets().open("guest/" + n); OutputStream f = new FileOutputStream(t)) { copy(i, f); } t.renameTo(new File(guest, n)); }
                prefs.edit().putLong("guest", made).commit();
            }
        } catch (Exception e) { throw new RuntimeException(e); }
    }

    static byte[] all(InputStream i) throws IOException { ByteArrayOutputStream b = new ByteArrayOutputStream(); copy(i, b); i.close(); return b.toByteArray(); }
    static long copy(InputStream i, OutputStream o) throws IOException { byte[] b = new byte[1 << 17]; long t = 0; for (int n; (n = i.read(b)) > 0; t += n) o.write(b, 0, n); return t; }
    static void delete(File f) { if (!Files.isSymbolicLink(f.toPath())) { File[] l = f.listFiles(); if (l != null) for (File x : l) delete(x); } f.delete(); }

    /** null when Apple's files are complete, "" when there are none, or the first one that is missing. */
    static String missing(File root) {
        if (!new File(root, "System").isDirectory()) return "";
        for (String n : NEEDED) if (!new File(root, n).exists()) return n;
        return new File(root, DYLD + "speech-library.pack").exists() || new File(root, DYLD + "dyld_shared_cache_x86_64h.06").exists() ? null : DYLD + "speech-library.pack";
    }
    static boolean ready() { return missing(apple) == null; }

    interface Progress { void at(long bytes); }
    static volatile boolean stop;
    static final class Stopped extends IOException { Stopped() { super("Import cancelled."); } }
    /** Fetches the zip file from a web link. If the connection breaks, the next try with the same link goes on from there. at: percent, or -1 when the size is not known. */
    static File download(String link, Progress p) throws IOException {
        File part = new File(dir, "Tahoe.zip.part"); if (link.matches("(?i)https?://(www\\.)?dropbox\\.com/.*")) link = link.replaceFirst("([?&])dl=0", "$1dl=1");
        String version = prefs.getString("partVersion", ""); long have = link.equals(prefs.getString("partLink", "")) ? part.length() : 0; if (have > 0 && have == prefs.getLong("partSize", 0)) return part;
        java.net.HttpURLConnection h; String at = link; int code;
        try {
            for (int k = 0; ; k++) { // Android does not follow a link from http to https by itself
                URL u = new URL(at); if (!u.getProtocol().matches("https?")) throw new IOException("not a web address"); h = (java.net.HttpURLConnection) u.openConnection(); h.setInstanceFollowRedirects(false); h.setConnectTimeout(15000); h.setReadTimeout(30000); h.setRequestProperty("Accept-Encoding", "identity"); h.setRequestProperty("User-Agent", "TahoeSpeech");
                if (have > 0 && !version.isEmpty()) { h.setRequestProperty("Range", "bytes=" + have + "-"); h.setRequestProperty("If-Range", version); }
                code = h.getResponseCode(); String to = h.getHeaderField("Location"); if (code / 100 != 3 || to == null) break; if (k == 8) throw new IOException("too many redirects"); at = new URL(u, to).toString(); h.disconnect();
            }
            if (code != 200 && code != 206) throw new IOException("the server answered " + code);
        } catch (IOException e) { throw new IOException("The link could not be opened: " + (e instanceof java.net.UnknownHostException ? "there is no such address, or no connection" : e.getMessage()), e); }
        try {
            if (code != 206) have = 0; long size = h.getContentLengthLong(); size = size > 0 ? size + have : 0; String tag = h.getHeaderField("ETag"), when = h.getHeaderField("Last-Modified");
            if (dir.getUsableSpace() < size * 4 - have) throw new IOException("There is not enough free space. " + (size * 4 / 100000000 + 1) / 10.0 + " GB is needed.");
            prefs.edit().putString("partLink", link).putLong("partSize", size).putString("partVersion", tag != null && tag.startsWith("\"") ? tag : when == null ? "" : when).commit(); boolean broke = false;
            try (InputStream i = new BufferedInputStream(h.getInputStream(), 1 << 17); OutputStream o = new FileOutputStream(part, have > 0)) {
                if (have == 0) { i.mark(4); boolean zip = i.read() == 'P' && i.read() == 'K'; i.reset(); if (!zip) throw new IOException("This link does not lead to a zip file. It has to be a direct link to the file, not to a page about it."); }
                byte[] b = new byte[1 << 17]; long was = -2;
                while (true) { int n; try { n = i.read(b); } catch (IOException e) { broke = true; break; } if (n <= 0) break; o.write(b, 0, n); have += n; if (stop) throw new Stopped(); long g = size > 0 ? have * 100 / size : -1; if (g != was) p.at(was = g); }
            }
            if (broke || size > 0 && have < size) throw new IOException("The connection broke. Try the same link again to go on from there."); return part;
        } finally { h.disconnect(); }
    }
    static void forgetPart() { delete(new File(dir, "Tahoe.zip.part")); prefs.edit().remove("partLink").remove("partSize").remove("partVersion").commit(); }

    /** Unpacks Tahoe.zip. The old files stay until the new ones are complete. */
    static void importZip(InputStream in, Progress p) throws Exception {
        File t = new File(dir, "Tahoe.new"); delete(t); t.mkdirs(); String base = t.getCanonicalPath() + "/"; long total = 0;
        try (ZipInputStream z = new ZipInputStream(new BufferedInputStream(in, 1 << 17))) {
            for (ZipEntry e; (e = z.getNextEntry()) != null; ) {
                String n = e.getName().replace('\\', '/'); int k = n.startsWith("System/") || n.startsWith("usr/") ? 0 : Math.max(n.indexOf("/System/"), n.indexOf("/usr/")) + 1;
                if (e.isDirectory() || n.startsWith("__MACOSX") || (k == 0 && !n.startsWith("System/") && !n.startsWith("usr/"))) continue;
                File f = new File(t, n.substring(k)); if (!f.getCanonicalPath().startsWith(base)) throw new IOException("This zip file is not safe to open.");
                f.getParentFile().mkdirs(); try (OutputStream o = new FileOutputStream(f)) { total += copy(z, o); } p.at(total); if (stop) throw new Stopped();
            }
            String m = missing(t); if (m != null) throw new IOException(m.isEmpty() ? "This zip file does not hold the Tahoe folder." : "The Tahoe folder in this zip file is not complete. Missing: " + m);
            for (String l : new String(all(new FileInputStream(new File(guest, "links.txt"))), StandardCharsets.UTF_8).split("\n")) {
                String[] a = l.trim().split("\t"); if (a.length != 2) continue; File f = new File(t, a[0]); f.getParentFile().mkdirs();
                if (!Files.exists(f.toPath(), java.nio.file.LinkOption.NOFOLLOW_LINKS)) Os.symlink(a[1], f.getPath());
            }
        } catch (EOFException | ZipException e) { delete(t); throw new IOException("This zip file is damaged or not complete. Copy it to this device again."); }
        catch (Exception e) { delete(t); throw e; }
        File old = new File(dir, "Tahoe.old"); delete(old); apple.renameTo(old); if (!t.renameTo(apple)) throw new IOException("The files could not be put in place."); delete(old); changed();
    }

    // ---- voices
    static synchronized Map<String, Map<String, List<String>>> voices() { // family: language: names
        if (found != null) return found;
        Map<String, Map<String, List<String>>> r = new LinkedHashMap<>();
        try {
            for (String f : FAMILIES) { JSONObject x = builtIn.optJSONObject(f); if (x == null) continue; for (Iterator<String> i = x.keys(); i.hasNext(); ) { String l = i.next(); JSONArray a = x.getJSONArray(l); for (int k = 0; k < a.length(); k++) add(r, f, l, a.getString(k)); } }
        } catch (JSONException e) { throw new RuntimeException(e); }
        String[] d = store.list(); if (d != null) for (String n : d) { String[] a = n.split("\\."); if (a.length == 4 && family(a[0]) >= 0 && !a[3].matches("neural.*|natural") && new File(store, n + "/AssetData").isDirectory()) add(r, a[0], a[1], a[2] + "." + a[3]); }
        for (Map<String, List<String>> m : r.values()) for (List<String> l : m.values()) Collections.sort(l, Comparator.comparing(Core::voiceName, String.CASE_INSENSITIVE_ORDER));
        return found = r;
    }
    private static void add(Map<String, Map<String, List<String>>> r, String f, String l, String n) { r.computeIfAbsent(f, k -> new TreeMap<>()).computeIfAbsent(l, k -> new ArrayList<>()).add(n); }
    static int family(String f) { return Arrays.asList(FAMILIES).indexOf(f); }
    static synchronized void changed() { found = null; generation++; }
    static String voiceName(String n) { // Samantha.enhanced: Samantha (Enhanced)
        int d = n.indexOf('.'); String b = d < 0 ? n : n.substring(0, d), q = d < 0 ? "" : n.substring(d + 1); b = (b.substring(0, 1).toUpperCase(Locale.ROOT) + b.substring(1)).replaceAll("(?<=[a-z])(?=[A-Z])", " ");
        switch (q) { case "": return b; case "gryphon": q = "Standard, slow to start"; break; case "gryphonHigh": q = "Standard High, slow to start"; break; default: q = q.substring(0, 1).toUpperCase(Locale.ROOT) + q.substring(1); }
        return b + " (" + q + ")"; }
    static Locale locale(String l) { return Locale.forLanguageTag(l); }
    static String languageName(String l) { return locale(l).getDisplayName(); }
    static String iso3(Locale l) { try { return l.getISO3Language(); } catch (MissingResourceException e) { return l.getLanguage(); } }
    static String iso3c(Locale l) { try { return l.getISO3Country(); } catch (MissingResourceException e) { return l.getCountry(); } }

    /** "eloquence en-US Reed": the voice chosen in the settings. */
    static String chosen() { String v = prefs.getString("voice", "eloquence en-US Reed"); return exists(v) ? v : "eloquence en-US Reed"; }
    static boolean exists(String v) { String[] a = v.split(" ", 3); if (a.length != 3) return false; Map<String, List<String>> m = voices().get(a[0]); return m != null && m.containsKey(a[1]) && m.get(a[1]).contains(a[2]); }
    static void choose(String v) { prefs.edit().putString("voice", v).putString("for." + iso3(locale(v.split(" ")[1])), v).commit(); }

    /** Android and screen readers ask once for the voice of a language and then go on asking for that name. This name stands for whatever is chosen in the app at that moment, so a new choice is heard at once. */
    private static final String CHOSEN = "Chosen in Tahoe Speech, ";
    static String chosenName(String lang) { return CHOSEN + lang; }
    /** The real voice behind a name from Android, or null. */
    static String real(String name) {
        if (name == null) return null; if (!name.startsWith(CHOSEN)) return exists(name) ? name : null;
        String l = name.substring(CHOSEN.length()); boolean known = false; for (Map<String, List<String>> f : voices().values()) known |= f.containsKey(l); if (!known) return null;
        Locale o = locale(l); return voiceFor(iso3(o), iso3c(o));
    }

    /** The voice for a language: the chosen one if it speaks it, else the one last chosen for it, else the same family, else any. */
    static String voiceFor(String lang3, String country3) {
        String c = chosen(), best = null; int score = -1;
        for (Map.Entry<String, Map<String, List<String>>> f : voices().entrySet()) for (Map.Entry<String, List<String>> l : f.getValue().entrySet()) {
            Locale o = locale(l.getKey()); if (!iso3(o).equals(lang3)) continue;
            boolean place = country3.isEmpty() || iso3c(o).equals(country3);
            for (String n : l.getValue()) {
                String v = f.getKey() + " " + l.getKey() + " " + n; int s = place && !country3.isEmpty() ? 100 : 0;
                if (v.equals(c)) s += 1000; else if (v.equals(prefs.getString("for." + lang3, null))) s += 500; // what the person chose wins over the country
                if (c.startsWith(f.getKey() + " ")) s += 40; if (n.equals(c.split(" ", 3)[2])) s += 20; if (n.equals("Reed") || n.equals("Fred") || n.equals("Samantha")) s += 2; if (f.getKey().equals("siri")) s -= 30;
                if (s > score) { score = s; best = v; }
            }
        }
        return best;
    }

    // ---- settings of each voice. Defaults are VoiceOver's own.
    static final class Setting { final String id, name; final int def, min, max; Setting(String i, String n, int d, int a, int b) { id = i; name = n; def = d; min = a; max = b; } boolean box() { return min == 0 && max == 1; } }
    static List<Setting> settings(String voice) {
        String[] a = voice.split(" ", 3); List<Setting> r = new ArrayList<>();
        if (a[0].equals("eloquence")) { JSONArray p = presets.optJSONArray(a[2]); String[] id = {"base", "", "inflection", "head", "roughness", "breathiness"}, nm = {"Pitch base", "", "Inflection", "Head size", "Roughness", "Breathiness"};
            for (int i = 0; i < 6; i++) if (i != 1) r.add(new Setting(id[i], nm[i], p.optInt(i), 0, 100));
            r.add(new Setting("boost", "Rate multiplier, percent", 100, 50, 200)); r.add(new Setting("hq", "Higher sample rate", 0, 0, 1)); r.add(new Setting("phrases", "Phrase prediction", 0, 0, 1)); r.add(new Setting("abbreviations", "Abbreviation dictionary", 1, 0, 1)); r.add(new Setting("community", "Community dictionary", 0, 0, 1)); }
        else if (a[0].equals("vocalizer")) { r.add(new Setting("timbre", "Timbre, percent", 100, 50, 200)); r.add(new Setting("pause", "Pause between sentences", 1, 0, 9)); }
        else if (a[0].equals("macintalk")) { r.add(new Setting("slowest", "Slowest rate, words a minute", 50, 50, 175)); r.add(new Setting("fastest", "Fastest rate, words a minute", 500, 176, 900)); r.add(new Setting("range", "Pitch range, percent", 100, 0, 200)); }
        r.add(new Setting("ultralow", "Equalizer, ultra low, decibels", 0, -20, 20)); r.add(new Setting("low", "Equalizer, low, decibels", 0, -20, 20)); r.add(new Setting("mid", "Equalizer, mid, decibels", 0, -20, 20)); r.add(new Setting("high", "Equalizer, high, decibels", 0, -20, 20));
        return r;
    }
    static String key(String voice, String id) { return "set." + voice + "." + id; }

    /** Android: 100 is normal for rate and pitch. VoiceOver's rate runs from 1/8 to 4 times normal. */
    static String options(String voice, int rate, int pitch) {
        String[] a = voice.split(" ", 3); double r = Math.max(0.125, rate / 100.0), m = Math.max(0.5, Math.min(2, pitch / 100.0)); Map<String, Integer> v = new HashMap<>(); StringBuilder o = new StringBuilder();
        for (Setting s : settings(voice)) v.put(s.id, prefs.getInt(key(voice, s.id), s.def));
        if (a[0].equals("eloquence")) {
            int b = v.get("base"), low = Math.min(40, b); double p = m < 1 ? low + (b - low) * (m - 0.5) * 2 : b + (m - 1) * (100 - b), s = r < 1 ? 6 + 44 * (r - 0.125) / 0.875 : Math.min(250, 50 + 125 * (r - 1) / 3);
            o.append("rate=").append(Math.round(s)).append(",pitch=").append(Math.round(p)).append(",volume=").append(presets.optJSONArray(a[2]).optInt(1));
            for (String k : new String[]{"inflection", "head", "roughness", "breathiness", "boost", "hq", "phrases", "abbreviations", "community"}) o.append(',').append(k).append('=').append(v.get(k));
        } else if (a[0].equals("vocalizer")) o.append(String.format(Locale.ROOT, "rate=%d,pitch=%d,volume=80,timbre=%d,pause=%d", Math.round(r < 1 ? 50 + 50 * r : Math.min(400, 100 * r)), Math.round(100 * m), v.get("timbre"), v.get("pause")));
        else if (a[0].equals("macintalk")) { int lo = v.get("slowest"), hi = v.get("fastest"); o.append(String.format(Locale.ROOT, "rate=%d,volume=1", Math.round(r < 1 ? lo + (175 - lo) * r : 175 + (hi - 175) * Math.min(3, r - 1)))); if (pitch != 100) o.append(String.format(Locale.ROOT, ",pitch=%+.2f", 12 * Math.log(m) / Math.log(2))); if (v.get("range") != 100) o.append(",range=").append(v.get("range")); }
        else o.append(String.format(Locale.ROOT, "rate=%.3f,pitch=%.3f,volume=0.8", r < 1 ? 0.5 + 0.5 * r : Math.min(4, r), m));
        for (String k : new String[]{"ultralow", "low", "mid", "high"}) if (v.get(k) != 0) o.append(',').append(k).append('=').append(v.get(k));
        return o.toString();
    }
    static String clean(String voice, String t) {
        t = t.replaceAll("[\\x00-\\x20\\x7f-\\x9f\\u2028\\u2029]+", " ");
        return voice.startsWith("eloquence") ? t.replace('`', ' ') : voice.startsWith("macintalk") ? t.replace("[[", "[ [") : t.replace('\\', ' '); // these start commands
    }
    static String loaderName(String voice) { String[] a = voice.split(" ", 3); return a[0] + " " + a[2] + " " + a[1]; }

    static Process start(boolean fetch, String... args) throws IOException {
        List<String> l = new ArrayList<>(Arrays.asList(program, new File(guest, "ttshost").getPath())); l.addAll(Arrays.asList(args));
        ProcessBuilder b = new ProcessBuilder(l).directory(dir).redirectError(new File("/dev/null")); Map<String, String> e = b.environment(); e.put("TAHOE_ROOT", apple.getPath()); e.put("TAHOE_VOICES", store.getPath()); if (fetch) e.put("TAHOE_FETCH", "1"); return b.start();
    }

    // ---- Apple's catalogue
    interface Report { void line(String kind, long a, long b); }
    /** Runs a catalogue command. The loader asks this app for each web file, because Android has no download program of its own. Returns the lines that are not progress. */
    static List<String> run(Report p, boolean[] stop, String... args) throws IOException {
        Process q = start(true, args); List<String> r = new ArrayList<>(); OutputStream w = q.getOutputStream();
        try (BufferedReader i = new BufferedReader(new InputStreamReader(q.getInputStream(), StandardCharsets.UTF_8))) {
            for (String l; (l = i.readLine()) != null; ) {
                if (l.startsWith("fetch ")) { String[] a = l.substring(6).split("\t", -1); String z; try { z = "" + fetch(a[0], new File(a[1]), a[2], a[3], Long.parseLong(a[4]), p, stop); } catch (Exception e) { Log.w(TAG, "download failed", e); z = "1"; } w.write(((stop[0] ? "stop" : z) + "\n").getBytes()); w.flush(); }
                else if (l.startsWith("progress ")) { String[] a = l.split(" "); p.line("progress", Long.parseLong(a[1]), Long.parseLong(a[2])); }
                else { r.add(l); if (l.equals("checking") || l.equals("unpacking")) p.line(l, 0, 0); }
            }
            int x = q.waitFor(); if (x != 0) r.add("exit " + x);
        } catch (InterruptedException e) { throw new IOException(e); } finally { q.destroy(); }
        return r;
    }
    private static int fetch(String url, File out, String body, String ca, long size, Report p, boolean[] stop) throws Exception {
        if (!url.startsWith("https://")) return 3;
        for (int go = 0; ; go++) try {
            long have = size > 0 && out.exists() ? out.length() : 0; if (size > 0 && have == size) return 0; if (have > size) { out.delete(); have = 0; }
            HttpsURLConnection c = (HttpsURLConnection) new URL(url).openConnection(); c.setConnectTimeout(20000); c.setReadTimeout(60000);
            if (!ca.isEmpty()) { KeyStore k = KeyStore.getInstance(KeyStore.getDefaultType()); k.load(null); try (InputStream i = new FileInputStream(ca)) { k.setCertificateEntry("apple", CertificateFactory.getInstance("X.509").generateCertificate(i)); } TrustManagerFactory t = TrustManagerFactory.getInstance(TrustManagerFactory.getDefaultAlgorithm()); t.init(k); SSLContext s = SSLContext.getInstance("TLS"); s.init(null, t.getTrustManagers(), null); c.setSSLSocketFactory(s.getSocketFactory()); }
            if (have > 0) c.setRequestProperty("Range", "bytes=" + have + "-");
            if (!body.isEmpty()) { c.setDoOutput(true); c.setRequestProperty("Content-Type", "application/json"); try (InputStream i = new FileInputStream(body); OutputStream o = c.getOutputStream()) { copy(i, o); } }
            int code = c.getResponseCode(); if (code != 200 && code != 206) { if (code < 500) return 22; throw new IOException("answer " + code); }
            try (InputStream i = c.getInputStream(); OutputStream o = new FileOutputStream(out, code == 206)) { long n = code == 206 ? have : 0, said = -1; byte[] b = new byte[1 << 16]; for (int k; (k = i.read(b)) > 0; ) { if (stop[0]) return 1; o.write(b, 0, k); n += k; if (size > 0 && n * 100 / size != said) { said = n * 100 / size; p.line("progress", n, size); } } }
            return 0;
        } catch (IOException e) { if (go == 4 || stop[0]) throw e; Thread.sleep(1000L << go); }
    }
}

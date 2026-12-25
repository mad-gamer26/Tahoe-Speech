package speech.tahoe;

import android.media.AudioFormat;
import android.speech.tts.*;
import android.util.Log;
import java.io.IOException;
import java.util.*;

public class TahoeService extends TextToSpeechService {
    private final LinkedList<Engine> engines = new LinkedList<>(); private volatile Engine now; private volatile int stops;

    @Override public void onCreate() {
        Core.init(this); super.onCreate();
        warm(); Core.prefs.registerOnSharedPreferenceChangeListener(chosen);
    }
    private final android.content.SharedPreferences.OnSharedPreferenceChangeListener chosen = (p, k) -> { if ("voice".equals(k)) warm(); }; // a field, because Android holds it only weakly
    /** Loads the chosen voice in the background, so that its first words come at once. */
    private void warm() {
        new Thread(() -> { try { synchronized (engines) { String v = Core.chosen(); if (gone || !Core.ready() || !engines.isEmpty() && engines.getFirst().voice.equals(v) && engines.getFirst().good()) return; engine(v).speak(Core.options(v, 100, 100), "a", (r, b) -> true); } } catch (Exception e) { Log.w(Core.TAG, "warming up", e); } }).start();
    }
    private volatile boolean gone; private String spoke;
    @Override public void onDestroy() { super.onDestroy(); gone = true; Core.prefs.unregisterOnSharedPreferenceChangeListener(chosen); synchronized (engines) { for (Engine e : engines) e.close(); engines.clear(); } }

    /** The running engine for a voice. Two are kept: the voice in use, and one more for text in another language. */
    private Engine engine(String v) throws IOException {
        for (Iterator<Engine> i = engines.iterator(); i.hasNext(); ) { Engine e = i.next(); if (!e.good()) { e.close(); i.remove(); } }
        for (Engine e : engines) if (e.voice.equals(v)) { engines.remove(e); engines.addFirst(e); return e; }
        while (engines.size() > 1) engines.removeLast().close();
        Engine e = new Engine(v); engines.addFirst(e); return e;
    }
    @Override protected int onIsLanguageAvailable(String l, String c, String variant) {
        if (!Core.ready()) return TextToSpeech.LANG_MISSING_DATA; int r = TextToSpeech.LANG_NOT_SUPPORTED;
        for (Map<String, List<String>> f : Core.voices().values()) for (String x : f.keySet()) { Locale o = Core.locale(x); if (Core.iso3(o).equals(l)) r = Math.max(r, c != null && !c.isEmpty() && Core.iso3c(o).equals(c) ? TextToSpeech.LANG_COUNTRY_AVAILABLE : TextToSpeech.LANG_AVAILABLE); }
        return r;
    }
    @Override protected String[] onGetLanguage() { Locale l = Core.locale(Core.chosen().split(" ")[1]); return new String[]{Core.iso3(l), Core.iso3c(l), ""}; }
    @Override protected int onLoadLanguage(String l, String c, String v) { return onIsLanguageAvailable(l, c, v); }
    @Override public String onGetDefaultVoiceNameFor(String l, String c, String v) { if (!Core.ready()) return null; String r = Core.voiceFor(l, c == null ? "" : c); return r == null ? null : Core.chosenName(r.split(" ")[1]); }
    @Override public int onIsValidVoiceName(String n) { return Core.real(n) != null ? TextToSpeech.SUCCESS : TextToSpeech.ERROR; }
    @Override public int onLoadVoice(String n) { return onIsValidVoiceName(n); }
    @Override public List<Voice> onGetVoices() {
        List<Voice> r = new ArrayList<>(); if (!Core.ready()) return r;
        for (Map.Entry<String, Map<String, List<String>>> f : Core.voices().entrySet()) for (Map.Entry<String, List<String>> l : f.getValue().entrySet()) for (String n : l.getValue())
            r.add(new Voice(f.getKey() + " " + l.getKey() + " " + n, Core.locale(l.getKey()), Voice.QUALITY_HIGH, Voice.LATENCY_LOW, false, Collections.emptySet()));
        Set<String> all = new TreeSet<>(); for (Map<String, List<String>> f : Core.voices().values()) all.addAll(f.keySet()); for (String l : all) r.add(new Voice(Core.chosenName(l), Core.locale(l), Voice.QUALITY_HIGH, Voice.LATENCY_LOW, false, Collections.emptySet()));
        return r;
    }
    @Override protected void onStop() { stops++; Engine e = now; if (e != null) e.stop(); }

    @Override protected void onSynthesizeText(SynthesisRequest q, SynthesisCallback cb) {
        String v = Core.real(q.getVoiceName()); if (v == null) v = Core.voiceFor(q.getLanguage(), q.getCountry() == null ? "" : q.getCountry());
        if (!Core.ready()) { cb.error(TextToSpeech.ERROR_NOT_INSTALLED_YET); return; } if (v == null) v = Core.chosen();
        int mine = stops; String t = Core.clean(v, String.valueOf(q.getCharSequenceText())); boolean[] begun = {false}; int max = cb.getMaxBufferSize();
        if (!t.trim().isEmpty()) for (int go = 0; ; go++) {
            Engine e = null;
            try {
                synchronized (engines) {
                    if (engines.isEmpty() || !engines.getFirst().voice.equals(v)) Log.i(Core.TAG, "loading " + v); e = engine(v); if (!v.equals(spoke)) Log.i(Core.TAG, "now speaking with " + (spoke = v)); now = e; if (stops != mine) return;
                    e.speak(Core.options(v, q.getSpeechRate(), q.getPitch()), t, (rate, b) -> {
                        if (!begun[0]) { begun[0] = true; if (cb.start(rate, AudioFormat.ENCODING_PCM_16BIT, 1) != TextToSpeech.SUCCESS) return false; }
                        for (int i = 0; i < b.length; i += max) if (stops != mine || cb.audioAvailable(b, i, Math.min(max, b.length - i)) != TextToSpeech.SUCCESS) return false; return true; });
                }
                break;
            } catch (IOException x) {
                Log.e(Core.TAG, "speaking failed", x); if (e != null && !String.valueOf(x.getMessage()).startsWith("error")) e.close();
                if (stops != mine) return; if (begun[0] || go == 1) { cb.error(); return; } // a fresh engine gets one more try
            } finally { now = null; }
        }
        if (!begun[0]) cb.start(22050, AudioFormat.ENCODING_PCM_16BIT, 1);
        cb.done();
    }
}

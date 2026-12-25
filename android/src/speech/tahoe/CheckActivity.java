package speech.tahoe;

import android.app.Activity;
import android.content.Intent;
import android.os.Bundle;
import android.speech.tts.TextToSpeech;
import java.util.*;

/** Answers Android's questions: are the voices there, and what is a good test sentence. */
public class CheckActivity extends Activity {
    @Override protected void onCreate(Bundle b) {
        super.onCreate(b); Core.init(this); Intent r = new Intent();
        if (TextToSpeech.Engine.ACTION_GET_SAMPLE_TEXT.equals(getIntent().getAction())) { setResult(TextToSpeech.LANG_AVAILABLE, r.putExtra(TextToSpeech.Engine.EXTRA_SAMPLE_TEXT, "Hello! This is Tahoe Speech.")); finish(); return; }
        TreeSet<String> l = new TreeSet<>(); for (Map<String, List<String>> f : Core.voices().values()) for (String x : f.keySet()) { Locale o = Core.locale(x); String c = Core.iso3c(o); l.add(Core.iso3(o) + (c.isEmpty() ? "" : "-" + c)); }
        boolean ok = Core.ready(); r.putStringArrayListExtra(TextToSpeech.Engine.EXTRA_AVAILABLE_VOICES, new ArrayList<>(ok ? l : new TreeSet<String>())); r.putStringArrayListExtra(TextToSpeech.Engine.EXTRA_UNAVAILABLE_VOICES, new ArrayList<>(ok ? new TreeSet<String>() : l));
        setResult(ok ? TextToSpeech.Engine.CHECK_VOICE_DATA_PASS : TextToSpeech.Engine.CHECK_VOICE_DATA_FAIL, r); finish();
    }
}

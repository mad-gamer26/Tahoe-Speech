package speech.tahoe;

import android.util.Log;
import java.io.*;
import java.nio.charset.StandardCharsets;

/** One running copy of the loader, with one voice loaded. It speaks one text at a time. */
final class Engine {
    interface Sink { boolean sound(int rate, byte[] pcm); }
    final String voice; final int generation = Core.generation; long used; private final Process p; private final DataInputStream in; private final OutputStream out; private volatile boolean busy, ended; private final Object lock = new Object();

    Engine(String voice) throws IOException {
        this.voice = voice; p = Core.start(false, "serve"); in = new DataInputStream(new BufferedInputStream(p.getInputStream(), 1 << 16)); out = p.getOutputStream();
        if (!line().startsWith("ready")) { close(); throw new IOException("the engine did not start"); }
    }
    private String line() throws IOException { ByteArrayOutputStream b = new ByteArrayOutputStream(); for (int c; (c = in.read()) != '\n'; ) { if (c < 0) { ended = true; throw new EOFException("the engine stopped"); } b.write(c); } return b.toString("UTF-8"); }

    /** Speaks, handing over sound as it is made. Returns false when it was cut short. */
    boolean speak(String options, String text, Sink s) throws IOException {
        used = System.nanoTime(); boolean cut = false;
        synchronized (lock) { busy = true; out.write((Core.loaderName(voice) + "\t" + options + "\t+\t" + text + "\n").getBytes(StandardCharsets.UTF_8)); out.flush(); }
        for (;;) {
            String[] a = line().split(" ", 3);
            if (a[0].equals("chunk")) { byte[] b = new byte[Integer.parseInt(a[2].trim()) * 2]; in.readFully(b); if (!cut && !s.sound(Integer.parseInt(a[1]), b)) { cut = true; stop(); } continue; }
            synchronized (lock) { busy = false; }
            if (a[0].equals("error")) throw new IOException(String.join(" ", a)); return !cut && a[0].equals("ok");
        }
    }
    void stop() { synchronized (lock) { if (busy) try { out.write("stop\n".getBytes()); out.flush(); } catch (IOException e) { Log.w(Core.TAG, "stop", e); } } }
    boolean good() { return !ended && p.isAlive() && generation == Core.generation; }
    void close() { ended = true; try { out.close(); } catch (IOException e) { } p.destroy(); }
}

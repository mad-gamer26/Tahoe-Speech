# What the Tahoe Speech synthesizer and its settings panel share: the loader program (tahoe.exe), the list of voices, warm starts and downloads.
import json, os, queue, re, shutil, subprocess, threading, time, zipfile
import languageHandler, NVDAState
from logHandler import log


CONFIG = NVDAState.WritePaths.configDir
PROGRAM = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "loader", "tahoe.exe")
APPLE = os.path.join(CONFIG, "Tahoe")  # Apple's files. The user puts them there; they are not part of the add-on
VOICES = os.path.join(CONFIG, "TahoeVoices")  # downloads
_LIBRARY = "System/Volumes/Preboot/Cryptexes/OS/System/Library/dyld/"
_SMALL = _LIBRARY + "speech-library.pack"  # the parts that speech uses, in one file
_FULL = tuple(_LIBRARY + "dyld_shared_cache_x86_64h" + x for x in ("", ".01", ".02", ".03", ".04", ".05", ".06"))  # a complete folder has these instead
NEEDED = ("usr/lib/dyld", "usr/share/icu", "System/Library/CoreServices/SystemVersion.plist", "System/Library/Components/CoreAudio.component", "System/Library/PrivateFrameworks/TextToSpeechKonaSupport.framework", "System/Library/PrivateFrameworks/TextToSpeechMauiSupport.framework")
PICTURES = os.path.join(VOICES, "ready")  # engines saved with a voice loaded, so that they start at once
NO_WINDOW, ABOVE_NORMAL, BELOW_NORMAL = 0x08000000, 0x00008000, 0x00004000
MAX_PICTURES = 8
FAMILIES = {"eloquence": "Eloquence", "macintalk": "MacinTalk", "siri": "Siri", "vocalizer": "Vocalizer"}
QUALITIES = {
	"compact": "Compact", "enhanced": "Enhanced", "premium": "Premium", "gryphon": "Standard", "gryphonHigh": "Standard High",
}
with open(os.path.join(os.path.dirname(__file__), "_tahoeVoices.json"), encoding="utf-8") as _f:
	_data = json.load(_f)
BUILT_IN = _data["voices"]  # family: language: names
PRESETS = _data["presets"]  # Eloquence: base pitch, volume, inflection, head size, roughness, breathiness
listeners = []  # called when voices were downloaded or removed


def appleFolder():
	"""Unpacking often leaves a folder inside a folder of the same name, so that is accepted too."""
	inner = os.path.join(APPLE, "Tahoe")
	return inner if os.path.isdir(inner) and not os.path.isdir(os.path.join(APPLE, "System")) else APPLE


def missing(root=None):
	"""None if Apple's files are in place, "folder" if there are none, or the first one that is not there."""
	root = root or appleFolder()
	if not os.path.isdir(os.path.join(root, "System")):
		return "folder"

	def lost(files):
		return next((x for x in files if not os.path.exists(os.path.join(root, x.replace("/", os.sep)))), None)

	library = lost([_SMALL]) and lost(_FULL)
	return lost(NEEDED) or (library and (_SMALL if library == _FULL[0] else library))


class Import:
	"""Unpacks Tahoe.zip, from a file or a web link, and puts the folder in place. The person's own zip file is left alone."""

	def __init__(self, path, onProgress, onDone):
		self.path, self.onProgress, self.onDone, self.stop = path, onProgress, onDone, False
		self.new = "\\\\?\\" + os.path.abspath(APPLE + ".new")  # this form allows long paths
		threading.Thread(target=self._run, name="tahoeImport", daemon=True).start()

	def cancel(self):
		self.stop = True

	def _run(self):
		error = None
		try:
			self._work()
		except InterruptedError:
			error = "cancelled"
		except zipfile.BadZipFile:
			error = _("This is not a zip file, or it is damaged.")
		except Exception as e:
			error = str(e) or repr(e)
			log.debugWarning("Tahoe speech: Apple's files were not imported", exc_info=True)
		if error:
			shutil.rmtree(self.new, ignore_errors=True)
		self.onDone(error)

	def _download(self, link):
		"""Fetches the zip file. If the connection breaks, the next try with the same link goes on from there."""
		import socket, urllib.request

		part, notes = APPLE + ".zip.part", APPLE + ".zip.part.json"
		if re.match(r"https?://(www\.)?dropbox\.com/", link):  # the shared page has the file itself behind dl=1
			link = re.sub(r"([?&])dl=0", r"\1dl=1", link)
		old, have = {}, 0
		try:
			with open(notes, encoding="utf-8") as f:
				old = json.load(f)
			have = os.path.getsize(part) if old["link"] == link else 0
		except (OSError, ValueError, KeyError):
			pass
		if have and have == old.get("size"):
			return part
		ask = {"User-Agent": "TahoeSpeech", "Accept-Encoding": "identity"}
		if have and old.get("version"):
			ask.update({"Range": f"bytes={have}-", "If-Range": old["version"]})
		try:
			r = urllib.request.urlopen(urllib.request.Request(link, headers=ask), timeout=30)
		except (OSError, ValueError) as e:  # a refused link, no connection, or not an address at all
			why = getattr(e, "reason", None) or e
			if isinstance(why, socket.gaierror):
				why = _("there is no such address, or no connection")
			raise OSError(_("The link could not be opened: {error}").format(error=why)) from e
		with r:
			if r.status != 206:
				have = 0
			size = int(r.headers.get("Content-Length") or 0)
			size = size and size + have
			tag = r.headers.get("ETag") or ""
			if shutil.disk_usage(CONFIG).free < size * 4 - have:
				raise OSError(_("There is not enough free space. {size} GB is needed.").format(size=round(size * 4 / 1e9 + 0.1, 1)))
			with open(part, "ab" if have else "wb") as f:
				with open(notes, "w", encoding="utf-8") as n:
					json.dump({"link": link, "size": size, "version": tag if tag.startswith('"') else r.headers.get("Last-Modified")}, n)
				first = not have
				while True:
					try:
						b = r.read(1 << 18)
					except OSError as e:
						raise OSError(_("The connection broke. Try the same link again to go on from there.")) from e
					if first and not b.startswith(b"PK"):
						f.close()
						self._forget()
						raise OSError(_("This link does not lead to a zip file. It has to be a direct link to the file, not to a page about it."))
					first = False
					if not b:
						break
					f.write(b)
					have += len(b)
					self.onProgress("download", have * 100 // size if size else 0)
					if self.stop:
						raise InterruptedError
		if size and have < size:
			raise OSError(_("The connection broke. Try the same link again to go on from there."))
		return part

	def _work(self):
		link = re.match(r"https?://", self.path, re.I)
		path = self._download(self.path) if link else self.path
		try:
			self._unpack(path)
		except (zipfile.BadZipFile, OSError):
			if link and not self.stop:  # the same file would fail again
				self._forget()
			raise
		if link:
			self._forget()

	def _forget(self):
		for x in (".zip.part", ".zip.part.json"):
			try:
				os.remove(APPLE + x)
			except OSError:
				pass

	def _unpack(self, path):
		shutil.rmtree(self.new, ignore_errors=True)
		with zipfile.ZipFile(path) as z:
			files = []
			for i in z.infolist():
				m = re.match(r"(?:[^/]+/)?((?:System|usr)/.+)", i.filename)  # with or without a folder around them
				if m and not i.is_dir() and not i.filename.startswith("__MACOSX"):
					names = m[1].split("/")
					if ".." in names or any(x in m[1] for x in "\\:"):
						raise OSError(_("This zip file is not safe to open."))
					files.append((i, names))
			if not files:
				raise OSError(_("This zip file does not hold the Tahoe folder."))
			total, done = sum(i.file_size for i, n in files) or 1, 0
			if shutil.disk_usage(CONFIG).free < total + (200 << 20):
				raise OSError(_("There is not enough free space. {size} GB is needed.").format(size=round(total / 1e9 + 0.3, 1)))
			for i, names in files:
				to = os.path.join(self.new, *names)
				os.makedirs(os.path.dirname(to), exist_ok=True)
				with z.open(i) as a, open(to, "wb") as b:
					while x := a.read(1 << 20):
						b.write(x)
						done += len(x)
						if self.stop:
							raise InterruptedError
				self.onProgress("import", done * 100 // total)
		if missing(self.new):
			raise OSError(_("The Tahoe folder in this zip file is not complete."))
		if os.path.isdir(APPLE):  # an incomplete folder makes way, but is not deleted
			os.rename(APPLE, f"{APPLE}.old{int(time.time())}")
		os.rename(self.new, APPLE)


def available():
	return os.path.isfile(PROGRAM) and missing() is None


def _environment(**more):
	return {**os.environ, "TAHOE_ROOT": appleFolder(), "TAHOE_VOICES": VOICES, **more}


def languageName(lang):
	return languageHandler.getLanguageDescription(lang.replace("-", "_")) or lang


def voiceName(name):
	"""Samantha.enhanced: Samantha (Enhanced)."""
	n, _dot, q = name.partition(".")
	n = re.sub(r"(?<=[a-z])(?=[A-Z])", " ", n[:1].upper() + n[1:])
	return f"{n} ({QUALITIES.get(q, q)})" if q else n


_found = None


def voices():
	"""family: language: names, with the downloaded voices."""
	global _found
	if _found is None:
		found = {f: {lang: list(names) for lang, names in x.items()} for f, x in BUILT_IN.items()}
		try:
			for d in os.listdir(VOICES):
				a = d.split(".")
				if len(a) == 4 and a[0] in FAMILIES and a[3] in QUALITIES and os.path.isdir(os.path.join(VOICES, d, "AssetData")):
					found.setdefault(a[0], {}).setdefault(a[1], []).append(f"{a[2]}.{a[3]}")
		except OSError:
			pass
		for x in found.values():
			for names in x.values():
				names.sort(key=lambda n: voiceName(n).lower())
		_found = found
	return _found


def changed():
	global _found
	_found = None
	for f in list(listeners):
		try:
			f()
		except Exception:
			log.error("Tahoe speech: updating after a change of voices failed", exc_info=True)


# ---- speaking styles of Siri voices, asked from Apple's engine once and then remembered
_stylesFile = os.path.join(VOICES, "styles.json")
_styles = None


def styles(voice):
	"""[key, name] pairs for a voice as the loader calls it."""
	global _styles
	if _styles is None:
		try:
			with open(_stylesFile, encoding="utf-8") as f:
				_styles = json.load(f)
		except (OSError, ValueError):
			_styles = {}
	return _styles.get(voice)


def _setStyles(voice, line):
	pairs = [x.split("=", 1) for x in line.split("|") if "=" in x]
	if styles(voice) != pairs:
		_styles[voice] = pairs
		with open(_stylesFile, "w", encoding="utf-8") as f:
			json.dump(_styles, f, ensure_ascii=False, indent=0)


# ---- engines
def pictureName(voice):
	return re.sub(r"[^A-Za-z0-9.-]", "_", voice)


def _start(args, priority):
	return subprocess.Popen(
		[PROGRAM, *args], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, creationflags=NO_WINDOW | priority, cwd=os.path.dirname(PROGRAM), env=_environment(),
	)


DIED = object()  # arrives instead of the end of the sound when the engine stopped unexpectedly


class Engine:
	"""One running copy of the loader, for one voice. It speaks one text at a time and keeps the voice loaded."""

	def __init__(self, voice):
		self.voice = voice
		self.used = time.monotonic()
		self.lock = threading.Lock()
		self.idle = threading.Event()
		self.idle.set()
		self.out = None  # queue that receives the current text's sound
		self.dead = False
		self.closing = False
		self.warm = False  # the voice is loaded
		self.ready = threading.Event()
		self.p = _start(["serve", pictureName(voice)], ABOVE_NORMAL)
		threading.Thread(target=self._read, name="tahoeEngine", daemon=True).start()

	def _end(self, what):
		with self.lock:
			out, self.out = self.out, None
			if what is DIED:
				self.dead = True
			self.idle.set()
		self.ready.set()
		if out:
			out.put(what)

	def _read(self):
		f = self.p.stdout
		try:
			while line := f.readline():
				a = line.split()
				if not a:
					continue
				if a[0] == b"ready":
					self.warm = len(a) > 1
					self.ready.set()
				elif a[0] == b"chunk":
					n = int(a[2]) * 2
					data = f.read(n)
					if len(data) != n:
						break
					if out := self.out:
						out.put((int(a[1]), data))
				else:
					if a[0] == b"error":
						log.error("Tahoe speech: %s" % line.decode("utf-8", "replace").strip())
					else:
						self.warm = True
					self._end(None)
		except Exception:
			log.error("Tahoe speech: reading failed", exc_info=True)
		if not self.closing:
			self._distrust()
		self._end(DIED)

	def _distrust(self):
		"""The loader ended by itself. If a damaged warm start was the reason, every later start would fail as well, so it goes; a new one is made later."""
		try:
			self.p.wait(2)  # Windows keeps the file for as long as the loader lives
		except Exception:
			self.p.kill()
		log.warning("Tahoe speech: the engine for %s stopped by itself (%s)" % (self.voice, self.p.poll()))
		try:
			os.remove(os.path.join(PICTURES, pictureName(self.voice)))
		except OSError:
			pass

	def start(self, options, text):
		q = queue.Queue()
		with self.lock:
			if self.dead or self.closing:
				raise OSError("the engine has stopped")
			self.used = time.monotonic()
			self.out = q
			self.idle.clear()
			self.p.stdin.write(f"{self.voice}\t{options}\t+\t{text}\n".encode("utf-8", "replace"))
			self.p.stdin.flush()
		return q

	def stop(self):
		with self.lock:
			if not self.idle.is_set() and not self.dead:
				try:
					self.p.stdin.write(b"stop\n")
					self.p.stdin.flush()
				except OSError:
					pass

	def close(self):
		self.closing = True
		try:
			self.p.stdin.close()  # the loader ends when its input does
			self.p.wait(1)
		except Exception:
			self.p.kill()


# ---- warm starts
_making = threading.Lock()


def makePicture(voice):
	"""The first run of some voices still prepares files of its own and cannot be saved. The second can."""
	return _makePicture(voice) or _makePicture(voice)


def _makePicture(voice):
	"""Makes sure the voice can start warm next time. Uses a quiet second copy of the loader, so speech is not held up."""
	with _making:
		if not available() or not NVDAState.shouldWriteToDisk():  # nothing is written on the sign-in screen
			return False
		p = _start(["serve", pictureName(voice)], BELOW_NORMAL)
		try:
			ok = False

			def ask(line):
				p.stdin.write(line.encode("utf-8") + b"\n")
				p.stdin.flush()
				while True:
					a = p.stdout.readline()
					if a.startswith(b"chunk"):
						p.stdout.read(int(a.split()[2]) * 2)
					else:
						return a.decode("utf-8", "replace").strip()

			ok = p.stdout.readline().split()[1:] == [b"warm"]
			siri = voice.startswith("siri ")
			if not ok and ask(f"{voice}\t\t+\ta").startswith("ok"):
				ok = ask(f"keep\t{pictureName(voice)}") == "kept"
			if ok and siri and styles(voice) is None:
				a = ask(f"{voice}\tinfo=1\t-\ta")
				if a.startswith("info"):
					_setStyles(voice, a[5:])
			p.stdin.close()
			p.wait(5)
		except Exception:
			log.debugWarning("Tahoe speech: no warm start for %s" % voice, exc_info=True)
		finally:
			if p.poll() is None:
				p.kill()
		try:
			f = os.path.join(PICTURES, pictureName(voice))
			if ok:
				os.utime(f)
			old = sorted((os.path.join(PICTURES, x) for x in os.listdir(PICTURES)), key=os.path.getmtime, reverse=True)
			for x in old[MAX_PICTURES:]:
				os.remove(x)
		except OSError:
			pass
		return ok


# ---- Apple's catalogue
class Item:
	"""One voice or pronunciation dictionary that Apple offers."""

	def __init__(self, line):
		self.id, self.family, self.lang, self.name, size, disk, self.state = line.split("\t")
		self.size, self.disk = int(size), int(disk)
		if self.family != "dictionary":
			self.name = voiceName(self.id.split(".", 2)[2])

	@property
	def voice(self):
		"""The voice as the loader calls it, or None for a dictionary."""
		return None if self.family == "dictionary" else f"{self.family} {self.id.split('.', 2)[2]} {self.lang}"


def _run(args):
	"""Runs one command of the loader. Raises an error with its message if it fails."""
	p = subprocess.run([PROGRAM, *args], stdin=subprocess.DEVNULL, capture_output=True, creationflags=NO_WINDOW, cwd=os.path.dirname(PROGRAM), env=_environment())
	if p.returncode:
		raise RuntimeError(_message(p.stderr))
	return p.stdout.decode("utf-8", "replace")


def _message(err):
	lines = [x for x in err.decode("utf-8", "replace").splitlines() if x.strip()]
	return re.sub(r"^\w+: ", "", lines[-1]) if lines else "The speech loader stopped unexpectedly"


def catalog(new=False):
	return [Item(x) for x in _run(["catalog"] + ["new"] * new).splitlines() if x.count("\t") == 6]


class Download:
	"""Downloads one item. progress(percent) and done(error or None) are called from another thread."""

	def __init__(self, item, progress, done):
		self.item, self.progress, self.done, self.cancelled = item, progress, done, False
		self.p = subprocess.Popen(
			[PROGRAM, "download", item.id], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE, creationflags=NO_WINDOW, cwd=os.path.dirname(PROGRAM),
			env=_environment(TAHOE_WATCH="1"),  # the loader then ends the transfer when its input closes
		)
		self.err = b""
		threading.Thread(target=self._errors, name="tahoeDownloadErrors", daemon=True).start()
		threading.Thread(target=self._read, name="tahoeDownload", daemon=True).start()

	def _errors(self):
		self.err = self.p.stderr.read()

	def _read(self):
		main = False
		for line in self.p.stdout:
			a = line.decode("utf-8", "replace").split()
			if a[:1] == ["downloading"]:
				main = a[1] == self.item.id  # the language's dictionary comes first when it is not here yet
			elif a[:1] == ["progress"] and main and len(a) > 2 and int(a[2]):
				self.progress(int(a[1]) * 100 // int(a[2]))
			elif a[:1] in (["checking"], ["unpacking"]) and main:
				self.progress(100)
		code = self.p.wait()
		time.sleep(0.05)
		changed()
		if self.cancelled:
			self.done("cancelled")
		else:
			self.done(_message(self.err) if code else None)

	def cancel(self):
		"""What has arrived is kept, and a later download goes on from there."""
		self.cancelled = True
		try:
			self.p.stdin.close()
		except OSError:
			pass

		def end():
			try:
				self.p.wait(4)
			except subprocess.TimeoutExpired:
				self.p.kill()  # it was past the transfer

		threading.Thread(target=end, name="tahoeDownloadEnd", daemon=True).start()


def remove(item):
	_run(["remove", item.id])
	if item.voice:
		try:
			os.remove(os.path.join(PICTURES, pictureName(item.voice)))
		except OSError:
			pass
	changed()

# The Tahoe Speech category in NVDA's settings (downloading and removing voices), and warm starts prepared in the background.
import os, threading, time
import config, globalPluginHandler, globalVars, gui, languageHandler, synthDriverHandler, ui, wx
from gui import guiHelper, nvdaControls
from gui.settingsDialogs import NVDASettingsDialog, SettingsPanel
from logHandler import log
from synthDrivers import _tahoeCore as core

DICTIONARY = "dictionary"


def size(n):
	return f"{n / 1e9:.1f} GB" if n >= 1e9 else f"{max(1, round(n / 1e6))} MB"


class Downloads:
	"""Runs downloads one after another. They go on when the settings window is closed."""

	def __init__(self):
		self.items = None  # Apple's list
		self.error = None
		self.waiting = []
		self.now = None
		self.percent = 0
		self.loading = False
		self.panel = None

	def load(self, new=False):
		if self.loading:
			return
		self.loading, self.error = True, None

		def run():
			try:
				items, error = core.catalog(new), None
			except Exception as e:
				items, error = None, str(e)
				log.debugWarning("Tahoe speech: no catalogue", exc_info=True)
			wx.CallAfter(loaded, items, error)

		def loaded(items, error):
			self.loading, self.error = False, error
			if items is not None:
				self.items = items
			self.show()

		threading.Thread(target=run, name="tahoeCatalogue", daemon=True).start()

	def show(self, only=None):
		if self.panel:
			self.panel.update(only)

	def add(self, item):
		if item is not self.item and item not in self.waiting:
			self.waiting.append(item)
			self.next()

	@property
	def item(self):
		return self.now.item if self.now else None

	def next(self):
		if self.now or not self.waiting:
			return
		item = self.waiting.pop(0)
		self.percent = 0
		try:
			self.now = core.Download(item, lambda p: wx.CallAfter(self._progress, p), lambda e: wx.CallAfter(self._done, item, e))
		except OSError as e:
			self._done(item, str(e))
		self.show()

	def _progress(self, percent):
		if self.now and percent != self.percent:
			self.percent = percent
			self.show(self.now.item)

	def _done(self, item, error):
		self.now = None
		title = name(item)
		if error == "cancelled":
			ui.message(_("Download of {name} cancelled").format(name=title))
		elif error:
			ui.message(_("{name} was not downloaded: {error}").format(name=title, error=error))
		else:
			ui.message(_("{name} downloaded").format(name=title))
			if item.voice:
				threading.Thread(target=core.makePicture, args=(item.voice,), name="tahoePicture", daemon=True).start()
		self.load()  # the new state of every item
		self.next()

	def cancel(self, item):
		if item in self.waiting:
			self.waiting.remove(item)
			self.show()
		elif item is self.item:
			self.now.cancel()

	def remove(self, item):
		def run():
			error = None
			try:
				if v := item.voice:
					synth = synthDriverHandler.getSynth()
					if synth and hasattr(synth, "letGo"):
						synth.letGo(v)
				core.remove(item)
			except Exception as e:
				error = str(e)
			wx.CallAfter(done, error)

		def done(error):
			ui.message(_("{name} was not removed: {error}").format(name=name(item), error=error) if error else _("{name} removed").format(name=name(item)))
			self.load()

		threading.Thread(target=run, name="tahoeRemove", daemon=True).start()


downloads = Downloads()


class AppleFiles:
	"""Imports Tahoe.zip, with spoken progress. It goes on when the settings window is closed."""

	def __init__(self):
		self.now, self.step, self.text, self.percent = None, None, "", 0

	def start(self, path):
		if self.now:
			return
		self.step, self.text, self.percent = None, _("Starting"), 0
		self.now = core.Import(path, lambda *a: wx.CallAfter(self._progress, *a), lambda e: wx.CallAfter(self._done, e))
		ui.message(self.text)
		downloads.show()

	def _progress(self, step, percent):
		if self.now and (step != self.step or percent // 10 != self.percent // 10):
			first, self.step, self.percent = step != self.step, step, percent
			self.text = (_("Downloading, {percent} percent") if step == "download" else _("Importing, {percent} percent")).format(percent=percent // 10 * 10)
			if first or percent // 10 % 2 == 0:
				ui.message(self.text)
			downloads.show()

	def _done(self, error):
		self.now = None
		if error:
			self.text = _("Import cancelled") if error == "cancelled" else error
		else:
			self.text = _("Apple's files are in place. Press NVDA+Control+S to choose Tahoe Speech.")
			threading.Thread(target=_prepare, name="tahoePrepare", daemon=True).start()
			downloads.load()
		ui.message(self.text)
		downloads.show()


files = AppleFiles()


def name(item):
	return _("{language} dictionary").format(language=core.languageName(item.lang)) if item.family == DICTIONARY else item.name


class TahoePanel(SettingsPanel):
	title = _("Tahoe Speech")

	@property
	def panelDescription(self):  # NVDA reads this when the category opens
		problem = core.missing()
		if problem == "folder":
			return _("Apple's speech files are not here yet. Nothing else works until they are. Import the file Tahoe.zip from this computer, or from a link.")
		if problem:
			return _("The Tahoe folder in NVDA's configuration folder is not complete. This is missing: {path}").format(path=problem)
		return _("Voices from Apple that can be added to the Tahoe Speech synthesizer. The pronunciation dictionary of a language is downloaded with its first voice.")

	def makeSettings(self, settingsSizer):
		helper = guiHelper.BoxSizerHelper(self, sizer=settingsSizer)
		row = guiHelper.ButtonHelper(wx.HORIZONTAL)
		self.importButton = row.addButton(self, label=_("&Import Tahoe.zip..."))
		self.linkButton = row.addButton(self, label=_("Import from lin&k..."))
		self.linkButton.Bind(wx.EVT_BUTTON, self.onLink)
		self.stopButton = row.addButton(self, label=_("Canc&el import"))
		helper.addItem(row)
		self.importButton.Bind(wx.EVT_BUTTON, self.onImport)
		self.stopButton.Bind(wx.EVT_BUTTON, lambda e: files.now and files.now.cancel())
		self.families = [None, "macintalk", "siri", "vocalizer", DICTIONARY]
		self.familyChoice = helper.addLabeledControl(_("Speech &family:"), wx.Choice, choices=[_("All")] + [core.FAMILIES[f] for f in self.families[1:4]] + [_("Pronunciation dictionaries")])
		self.familyChoice.SetSelection(0)
		self.languages = [None]
		self.languageChoice = helper.addLabeledControl(_("&Language:"), wx.Choice, choices=[_("All")])
		self.languageChoice.SetSelection(0)
		self.wanted = self._startLanguage()
		self.onlyHere = helper.addItem(wx.CheckBox(self, label=_("Show only do&wnloaded voices")))
		self.list = helper.addLabeledControl(_("&Voices:"), nvdaControls.AutoWidthColumnListCtrl, autoSizeColumn=1, style=wx.LC_REPORT | wx.LC_SINGLE_SEL, size=self.scaleSize((550, 250)))
		for i, (t, w) in enumerate(((_("Voice"), 200), (_("Status"), 110), (_("Size"), 70), (_("Family"), 90), (_("Language"), 150))):
			self.list.InsertColumn(i, t, width=self.scaleSize(w))
		buttons = guiHelper.ButtonHelper(wx.HORIZONTAL)
		self.getButton = buttons.addButton(self, label=_("&Download"))
		self.cancelButton = buttons.addButton(self, label=_("Cancel do&wnload"))
		self.removeButton = buttons.addButton(self, label=_("&Remove"))
		self.newButton = buttons.addButton(self, label=_("Check for &new voices"))
		self.folderButton = buttons.addButton(self, label=_("&Open configuration folder"))
		helper.addItem(buttons)
		self.state = helper.addItem(wx.StaticText(self, label=""))
		self.gauge = helper.addItem(wx.Gauge(self, range=100, size=self.scaleSize((550, 15))))
		self.gauge.Hide()
		self.rows = []
		for c in (self.familyChoice, self.languageChoice):
			c.Bind(wx.EVT_CHOICE, lambda e: self.fill())
		self.onlyHere.Bind(wx.EVT_CHECKBOX, lambda e: self.fill())
		self.list.Bind(wx.EVT_LIST_ITEM_SELECTED, lambda e: self.buttons())
		self.list.Bind(wx.EVT_LIST_ITEM_DESELECTED, lambda e: self.buttons())
		self.getButton.Bind(wx.EVT_BUTTON, self.onDownload)
		self.cancelButton.Bind(wx.EVT_BUTTON, self.onCancelDownload)
		self.removeButton.Bind(wx.EVT_BUTTON, self.onRemove)
		self.newButton.Bind(wx.EVT_BUTTON, lambda e: (downloads.load(True), self.update()))
		self.folderButton.Bind(wx.EVT_BUTTON, lambda e: os.startfile(core.CONFIG))
		self.Bind(wx.EVT_WINDOW_DESTROY, self.onDestroy)
		downloads.panel = self
		if core.available() and not downloads.items:
			downloads.load()
		self.update()

	def onDestroy(self, evt):
		if evt.GetEventObject() is self and downloads.panel is self:
			downloads.panel = None
		evt.Skip()

	def _startLanguage(self):
		synth = synthDriverHandler.getSynth()
		if synth and synth.name == "tahoeSpeech":
			return synth.voice.split(" ")[1]
		return (languageHandler.getLanguage() or "en").replace("_", "-")

	def update(self, only=None):
		"""Shows the present state: of one item, or of everything."""
		if only:
			if only in self.rows:
				self.list.SetItem(self.rows.index(only), 1, self.status(only))
			self.gauge.SetValue(downloads.percent)
			return
		if downloads.items and len(self.languages) == 1:
			langs = sorted({i.lang for i in downloads.items}, key=lambda x: core.languageName(x).lower())
			self.languages = [None] + langs
			self.languageChoice.Set([_("All")] + [core.languageName(x) for x in langs])
			w = self.wanted.lower()
			best = next((x for x in langs if x.lower() == w), None) or next((x for x in langs if x.split("-")[0].lower() == w.split("-")[0]), None)
			if w == "en":
				best = "en-US"
			self.languageChoice.SetSelection(self.languages.index(best))
		self.fill()
		have = core.available()
		labels = [c.GetPrevSibling() for c in (self.familyChoice, self.languageChoice, self.list)]
		for c, on in ((self.importButton, not have), (self.linkButton, not have), (self.stopButton, not have), *((x, have) for x in (*labels, self.familyChoice, self.languageChoice, self.onlyHere, self.list, self.getButton, self.cancelButton, self.removeButton, self.newButton))):
			if isinstance(c, wx.Window) and c.IsShown() != on:
				if not on and c.HasFocus():
					self.folderButton.SetFocus()
				c.Show(on)
		if files.now and (self.importButton.HasFocus() or self.linkButton.HasFocus()):
			self.stopButton.Enable()
			self.stopButton.SetFocus()
		self.importButton.Enable(not files.now)
		self.linkButton.Enable(not files.now)
		if not files.now and self.stopButton.HasFocus():
			self.importButton.SetFocus()
		self.stopButton.Enable(bool(files.now))
		self.Layout()
		if not have:
			text = files.text or self.panelDescription
		elif downloads.loading:
			text = _("Getting the list of voices")
		elif downloads.error:
			text = _("The list could not be loaded: {error}").format(error=downloads.error)
		elif downloads.item:
			text = _("Downloading {name}").format(name=name(downloads.item))
		else:
			text = ""
		if text != self.state.GetLabel():
			self.state.SetLabel(text)
		self.gauge.Show(bool(downloads.item or files.now))
		self.gauge.SetValue(downloads.percent if downloads.item else files.percent if files.now else 0)

	def status(self, item):
		if downloads.item and item.id == downloads.item.id:
			return _("Downloading, {percent}%").format(percent=downloads.percent)
		if any(item.id == x.id for x in downloads.waiting):
			return _("Waiting")
		return {"installed": _("Downloaded"), "update": _("Update available")}.get(item.state, _("Not downloaded"))

	def chosen(self):
		i = self.list.GetFirstSelected()
		return self.rows[i] if 0 <= i < len(self.rows) else None

	def fill(self):
		f, l = self.families[self.familyChoice.GetSelection()], self.languages[self.languageChoice.GetSelection()]
		rows = [
			i for i in downloads.items or ()
			if (not f or i.family == f) and (not l or i.lang == l) and (not self.onlyHere.IsChecked() or i.state != "available")
		]
		rows.sort(key=lambda i: (name(i).lower(), core.languageName(i.lang).lower()))
		old = self.chosen()
		if [i.id for i in rows] != [i.id for i in self.rows]:
			self.list.Freeze()
			self.list.DeleteAllItems()
			for n, i in enumerate(rows):
				self.list.Append((name(i), self.status(i), size(i.size), core.FAMILIES.get(i.family, _("Dictionary")), core.languageName(i.lang)))
			self.list.Thaw()
			at = next((n for n, i in enumerate(rows) if old and i.id == old.id), 0)
			self.rows = rows
			if rows:
				self.list.Select(at)
				self.list.Focus(at)
		else:  # the same voices: only their state is new, and the reading position stays
			self.rows = rows
			for n, i in enumerate(rows):
				if self.list.GetItemText(n, 1) != self.status(i):
					self.list.SetItem(n, 1, self.status(i))
		self.buttons()

	def buttons(self):
		i = self.chosen()
		busy = i and self.status(i) and (any(i.id == x.id for x in downloads.waiting) or (downloads.item and downloads.item.id == i.id))
		for b, on in (
			(self.getButton, i and not busy and i.state != "installed"),
			(self.cancelButton, busy),
			(self.removeButton, i and not busy and i.state != "available"),
			(self.newButton, not downloads.loading and core.available()),
		):
			if b.IsEnabled() != bool(on):
				if not on and b.HasFocus():
					self.list.SetFocus()
				b.Enable(bool(on))

	def onImport(self, evt):
		with wx.FileDialog(self, _("Choose Tahoe.zip"), wildcard=_("Zip files") + " (*.zip)|*.zip", style=wx.FD_OPEN | wx.FD_FILE_MUST_EXIST) as d:
			if d.ShowModal() == wx.ID_OK:
				files.start(d.GetPath())

	def onLink(self, evt):
		with wx.TextEntryDialog(self, _("Link to the zip file. Use only a link you trust:"), _("Import from link")) as d:
			while d.ShowModal() == wx.ID_OK:
				link = d.GetValue().strip()
				if link.lower().startswith(("http://", "https://")):
					files.start(link)
					return
				gui.messageBox(_("The link has to start with http:// or https://"), _("Import from link"), wx.OK | wx.ICON_ERROR, self)

	def onDownload(self, evt):
		if i := self.chosen():
			ui.message(_("Downloading {name}, {size}").format(name=name(i), size=size(i.size)))
			downloads.add(i)
			self.update()

	def onCancelDownload(self, evt):
		if i := self.chosen():
			downloads.cancel(next((x for x in (downloads.item, *downloads.waiting) if x and x.id == i.id), i))

	def onRemove(self, evt):
		i = self.chosen()
		if i and gui.messageBox(_("Remove {name} from this computer? It can be downloaded again.").format(name=name(i)), _("Remove voice"), wx.YES_NO | wx.ICON_QUESTION, self) == wx.YES:
			downloads.remove(i)

	def onSave(self):
		pass


def _prepare():
	"""Makes warm starts for the voices that are likely to be chosen first."""
	time.sleep(15)
	try:
		x = core.voices()
		want = [f"{f} {n} en-US" for f, n in (("eloquence", "Reed"), ("vocalizer", "Samantha"), ("macintalk", "Fred")) if n in x.get(f, {}).get("en-US", ())]
		if config.conf["speech"].isSet("tahoeSpeech"):
			c = config.conf["speech"]["tahoeSpeech"].dict()
			family, _space, lang = str(c.get("voice")).partition(" ")
			if c.get("variant") in x.get(family, {}).get(lang, ()):
				want.append(f"{family} {c['variant']} {lang}")
		for v in dict.fromkeys(want):
			core.makePicture(v)
	except Exception:
		log.error("Tahoe speech: preparing warm starts failed", exc_info=True)


class GlobalPlugin(globalPluginHandler.GlobalPlugin):
	def __init__(self):
		super().__init__()
		self.on = not globalVars.appArgs.secure
		if self.on:
			NVDASettingsDialog.categoryClasses.append(TahoePanel)
			if core.available():
				threading.Thread(target=_prepare, name="tahoePrepare", daemon=True).start()

	def terminate(self):
		if self.on:
			NVDASettingsDialog.categoryClasses.remove(TahoePanel)
			if downloads.now:
				downloads.now.cancel()
			if files.now:
				files.now.cancel()
		super().terminate()

import AppKit
// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Braden Bowdish
// The mod library: each mod unpacked into its own folder under <game>/Mods, laid out like the game's Data folder,
// and installed by copying its files into Data. What installing replaced is kept, and put back on uninstall.
import Foundation

struct Mod: Codable, Identifiable, Hashable {
  var id: String { name }
  var name: String
  var installed = false
  var files: [String] = []  // what installing put under Data (paths relative to Data)
  var backedUp: [String] = []  // of those, the ones that replaced a file, which is kept in Mods/.backup
  var addedPlugins: [String] = []  // plugin names this app added to plugins.txt
  var added = Date()
  var notes: [String] = []
  var order: Int?  // installed after every mod with a lower number: decides whose copy of a shared file is in Data
}

/// A mod that ships several option folders: the user picks which to use.
struct PendingImport: Identifiable {
  let id = UUID()
  let name: String
  let staging: URL
  let options: [URL]
  var chosen: Set<URL>
}

struct SimpleError: LocalizedError {
  let text: String
  var errorDescription: String? { text }
}

@MainActor
final class Library: ObservableObject {
  @Published var gameDir: URL?
  @Published var mods: [Mod] = []
  @Published var busy: String?  // what is being done ("Unpacking"), nil when idle
  @Published var busyItem: String?  // on which file or mod
  @Published var step = 0  // "step of steps" when a job has several parts
  @Published var steps = 0
  @Published var message: String?
  @Published var pending: PendingImport?
  @Published var plugins: [Plugin] = []  // the load order (LoadOrder.swift)
  private(set) var portExecutable: URL?  // the port's own program, when it opened this app: it answers "works here"
  @Published var archiveInvalidation: Bool {
    didSet { UserDefaults.standard.set(archiveInvalidation, forKey: "archiveInvalidation") }
  }
  private(set) var supportDir: URL
  private let fm = FileManager.default

  init() {
    let d = UserDefaults.standard
    archiveInvalidation = d.object(forKey: "archiveInvalidation") as? Bool ?? true
    // The port's settings and saves, as the port picks them: "userdata" in the port's folder when this project is
    // the port's fnv-mac-mod-manager submodule (or, checked out on its own, sits beside an fnv-mac folder) and that
    // folder holds the port (made here if the game hasn't run yet), unless the launcher's "Settings and saves" is set
    // to Application Support; else Application Support. The port passes its own with --data.
    let above = Bundle.main.bundleURL.deletingLastPathComponent().deletingLastPathComponent()
      .deletingLastPathComponent()
    let isPort = { (u: URL) in FileManager.default.fileExists(atPath: u.appendingPathComponent("game.c").path) }
    let port = isPort(above) ? above : above.appendingPathComponent("fnv-mac")
    let choice = CFPreferencesCopyAppValue("FNVDataLocation" as CFString, "com.bmbowdish.fnv-recomp" as CFString)
      as? String
    if choice != "appsupport", isPort(port) {
      supportDir = port.appendingPathComponent("userdata")
      try? FileManager.default.createDirectory(at: supportDir, withIntermediateDirectories: true)
    } else {
      supportDir = FileManager.default.homeDirectoryForCurrentUser.appendingPathComponent(
        "Library/Application Support/fnv-recomp")
    }
    var game: String? = d.string(forKey: "gameDir")
    let args = CommandLine.arguments
    for (i, a) in args.enumerated() where i + 1 < args.count {
      if a == "--game" { game = args[i + 1] }
      if a == "--data" { supportDir = URL(fileURLWithPath: args[i + 1]) }
      if a == "--port", !args[i + 1].isEmpty { d.set(args[i + 1], forKey: "portExecutable") }
    }
    portExecutable = d.string(forKey: "portExecutable").map { URL(fileURLWithPath: $0) }
    if let g = game, FileManager.default.fileExists(atPath: g + "/Data") {
      gameDir = URL(fileURLWithPath: g)
      d.set(g, forKey: "gameDir")
      load()
    }
  }

  var dataDir: URL? { gameDir?.appendingPathComponent("Data") }
  var modsDir: URL? { gameDir?.appendingPathComponent("Mods") }
  private var stateFile: URL? { modsDir?.appendingPathComponent("mods.json") }
  private var backupDir: URL? { modsDir?.appendingPathComponent(".backup") }
  private var pluginsTxt: URL { supportDir.appendingPathComponent("FalloutNV/plugins.txt") }
  var pluginsFile: URL { pluginsTxt }
  /// The names plugins.txt lists (nil: there is no plugins.txt yet).
  func pluginLines() -> [String]? {
    readPlugins()?.map { $0.trimmingCharacters(in: .whitespaces) }.filter {
      !$0.isEmpty && !$0.hasPrefix("#")
    }
  }

  // MARK: the game folder and the list

  func chooseGameFolder() {
    let p = NSOpenPanel()
    p.canChooseDirectories = true
    p.canChooseFiles = false
    p.allowsMultipleSelection = false
    p.message = "Choose your Fallout: New Vegas folder (the one with FalloutNV.exe and Data)."
    if p.runModal() == .OK, let u = p.url { setGameDir(u) }
  }
  func setGameDir(_ url: URL) {
    guard fm.fileExists(atPath: url.appendingPathComponent("Data").path) else {
      message = "That folder has no Data folder inside it. Choose the game folder itself."
      return
    }
    gameDir = url
    UserDefaults.standard.set(url.path, forKey: "gameDir")
    load()
  }
  func load() {
    guard let modsDir, let stateFile else {
      mods = []
      return
    }
    try? fm.createDirectory(at: modsDir, withIntermediateDirectories: true)
    var list: [Mod] = []
    if let d = try? Data(contentsOf: stateFile),
      let l = try? JSONDecoder().decode([Mod].self, from: d)
    {
      list = l
    }
    let folders =
      ((try? fm.contentsOfDirectory(
        at: modsDir, includingPropertiesForKeys: [.isDirectoryKey], options: [.skipsHiddenFiles]))
      ?? [])
      .filter { Archive.isDirectory($0) }.map { $0.lastPathComponent }
    list.removeAll { !folders.contains($0.name) && !$0.installed }
    for f in folders where !list.contains(where: { $0.name == f }) { list.append(Mod(name: f)) }
    mods = list.sorted { $0.name.localizedStandardCompare($1.name) == .orderedAscending }
    reloadPlugins()
  }
  private func save() {
    guard let stateFile else { return }
    let e = JSONEncoder()
    e.outputFormatting = [.prettyPrinted, .sortedKeys]
    if let d = try? e.encode(mods) { try? d.write(to: stateFile, options: .atomic) }
  }
  func folder(of name: String) -> URL? { modsDir?.appendingPathComponent(name) }
  func libraryFiles(of name: String) -> [String] {
    guard let f = folder(of: name) else { return [] }
    return Archive.files(under: f)
  }

  // MARK: adding

  func pickAndAdd() {
    let p = NSOpenPanel()
    p.canChooseDirectories = true
    p.canChooseFiles = true
    p.allowsMultipleSelection = true
    p.message = "Choose mod archives (7z, zip, rar) or folders."
    if p.runModal() == .OK { add(p.urls) }
  }
  func add(_ urls: [URL]) {
    guard gameDir != nil else {
      message = "Choose the game folder first."
      return
    }
    Task {
      for (i, u) in urls.enumerated() { await addOne(u, number: i + 1, of: urls.count) }
      busy = nil
      busyItem = nil
      step = 0
      steps = 0
    }
  }
  private func uniqueName(_ base: String) -> String {
    var name = base.isEmpty ? "Mod" : base
    var n = 2
    while mods.contains(where: { $0.name.caseInsensitiveCompare(name) == .orderedSame }) {
      name = "\(base) \(n)"
      n += 1
    }
    return name
  }
  /// One dropped item. `named`: the mod's name when it is an item of a folder of several mods (the folder's own name
  /// for its Data folder, the folder's name and the subfolder's for a loose Data subfolder).
  private func addOne(_ url: URL, number: Int, of count: Int, named: String? = nil) async {
    let isDir = Archive.isDirectory(url)
    if isDir, let items = await Task.detached(operation: { Archive.collectionItems(in: url) }).value {
      let parent = url.lastPathComponent
      for (k, item) in items.enumerated() {
        let n = item.lastPathComponent
        let name: String? =
          n.lowercased() == "data" ? parent : Archive.dataFolderName(item) != nil ? "\(parent) \(n)" : nil
        await addOne(item, number: k + 1, of: items.count, named: name)
      }
      message =
        "\(parent) holds several mods, so each was added on its own: "
        + items.map { $0.lastPathComponent }.joined(separator: ", ")
        + ". Remove any you don't want before installing."
      return
    }
    let base = named ?? (isDir ? url.lastPathComponent : url.deletingPathExtension().lastPathComponent)
    let name = uniqueName(base)
    busy = isDir ? "Adding" : "Unpacking"
    busyItem = url.lastPathComponent
    step = number
    steps = count
    defer {
      busy = nil
      busyItem = nil
    }
    // unpacked next to the library (same disk), so the result is moved into place rather than copied
    let staging = (modsDir ?? fm.temporaryDirectory).appendingPathComponent(
      ".staging-\(UUID().uuidString)")
    do {
      let top: URL
      if isDir {
        top = url
      } else if Archive.isArchive(url) {
        try await Task.detached { try Archive.extract(url, to: staging) }.value
        top = staging
      } else {
        throw SimpleError(
          text:
            "\(url.lastPathComponent) is not a folder or an archive this app can open (7z, zip, rar)."
        )
      }
      if isDir, let sub = Archive.dataFolderName(url) {  // "Textures", "nvse": the folder itself goes into Data
        try await store(name: name, roots: [url], recognised: true, movingFrom: staging, under: sub)
        return
      }
      var roots = await Task.detached { Archive.dataRoots(in: top) }.value
      if roots.isEmpty {  // a set of archives (a pack in parts): each is unpacked and they are combined in order
        let parts = Archive.archives(in: top)
        var all: [URL] = []
        for (k, part) in parts.enumerated() {
          busy = "Unpacking"
          busyItem = part.lastPathComponent
          step = k + 1
          steps = parts.count
          let d = staging.appendingPathComponent("part\(k)")
          try await Task.detached { try Archive.extract(part, to: d) }.value
          all += await Task.detached { Archive.dataRoots(in: d) }.value
        }
        if !all.isEmpty {
          busy = "Putting the parts together"
          busyItem = name
          step = 0
          steps = 0
          try await store(name: name, roots: all, recognised: true, movingFrom: staging)
          try? fm.removeItem(at: staging)
          return
        }
        roots = []
      }
      if roots.count > 1 {
        pending = PendingImport(name: name, staging: staging, options: roots, chosen: [roots[0]])
        return
      }
      try await store(
        name: name, roots: roots.isEmpty ? [top] : roots, recognised: !roots.isEmpty,
        movingFrom: staging)
      try? fm.removeItem(at: staging)
    } catch {
      message = error.localizedDescription
      try? fm.removeItem(at: staging)
    }
  }
  func confirmPending() {
    guard let p = pending else { return }
    pending = nil
    busy = "Adding"
    busyItem = p.name
    step = 0
    steps = 0
    Task {
      do {
        try await store(
          name: p.name, roots: p.options.filter { p.chosen.contains($0) }, recognised: true,
          movingFrom: p.staging)
      } catch { message = error.localizedDescription }
      try? fm.removeItem(at: p.staging)
      busy = nil
      busyItem = nil
    }
  }
  func cancelPending() {
    if let p = pending { try? fm.removeItem(at: p.staging) }
    pending = nil
  }
  /// Puts a folder's files into another, replacing what is there. Files that were unpacked by this app are moved.
  nonisolated static func merge(_ src: URL, into dest: URL, moving: Bool) throws {
    let fm = FileManager.default
    for rel in Archive.files(under: src) {
      let from = src.appendingPathComponent(rel)
      let to = dest.appendingPathComponent(rel)
      try fm.createDirectory(at: to.deletingLastPathComponent(), withIntermediateDirectories: true)
      if fm.fileExists(atPath: to.path) { try fm.removeItem(at: to) }
      if moving { try fm.moveItem(at: from, to: to) } else { try fm.copyItem(at: from, to: to) }
    }
  }
  /// `under`: a folder inside the mod the roots' files go in (a Data subfolder dropped on its own).
  private func store(
    name: String, roots: [URL], recognised: Bool, movingFrom staging: URL, under: String? = nil
  ) async throws {
    guard let modsDir else { return }
    guard !roots.isEmpty else { throw SimpleError(text: "Nothing was chosen to add.") }
    let top = modsDir.appendingPathComponent(name)
    let dest = under.map { top.appendingPathComponent($0) } ?? top
    try await Task.detached {
      try FileManager.default.createDirectory(at: dest, withIntermediateDirectories: true)
      let stagingPath = staging.standardizedFileURL.path + "/"
      for r in roots {
        try Library.merge(r, into: dest, moving: r.standardizedFileURL.path.hasPrefix(stagingPath))
      }
    }.value
    var m = Mod(name: name)
    if !recognised {
      m.notes.append(
        "Its layout wasn't recognised, so the whole folder was kept as it is. Check its files before installing."
      )
    }
    mods.append(m)
    mods.sort { $0.name.localizedStandardCompare($1.name) == .orderedAscending }
    save()
  }

  // MARK: installing

  /// Windows program files (.dll, .exe, .asi) never go into the game: the Mac can't run them. The script extenders
  /// the port knows are done by its own extension instead; the rest have no Mac counterpart.
  nonisolated static func isWindowsBinary(_ rel: String) -> Bool {
    ["dll", "exe", "asi"].contains((rel as NSString).pathExtension.lowercased())
  }
  /// What the port does in place of the Windows plugins it knows, by file name.
  nonisolated static let portProvides: [String: String] = [
    "nvse_1_4.dll": "xNVSE", "nvse_steam_loader.dll": "xNVSE", "nvse_loader.exe": "xNVSE",
    "nvse_editor_1_4.dll": "xNVSE", "jip_nvse.dll": "JIP LN NVSE (in part)",
    "johnnyguitar.dll": "JohnnyGuitar NVSE (in part)", "mcm.dll": "The Mod Configuration Menu",
    "ui_organizer.dll": "UI Organizer (menu extensions)",
  ]
  /// A mod's Windows program files: what the port does itself, and the files nothing on the Mac stands in for.
  nonisolated static func windowsBinaries(_ files: [String]) -> (provided: [String], missing: [String]) {
    var provided = Set<String>()
    var missing: [String] = []
    for f in files where isWindowsBinary(f) {
      let name = (f as NSString).lastPathComponent
      if let p = portProvides[name.lowercased()] { provided.insert(p) } else { missing.append(name) }
    }
    return (provided.sorted(), missing.sorted { $0.localizedStandardCompare($1) == .orderedAscending })
  }

  /// Documents at the top of a mod and its installer folder stay out of Data.
  nonisolated static func installable(_ rel: String) -> Bool {
    if isWindowsBinary(rel) { return false }
    let parts = rel.split(separator: "/")
    if parts.first?.lowercased() == "fomod" { return false }
    if parts.count == 1
      && Archive.documentExtensions.contains((rel as NSString).pathExtension.lowercased())
    {
      return false
    }
    return true
  }
  /// Other installed mods that already put some of this mod's files in Data, with how many.
  func overlaps(of name: String) -> [(mod: String, count: Int)] {
    let mine = Set(
      libraryFiles(of: name).filter { Library.installable($0) }.map { $0.lowercased() })
    var out: [(mod: String, count: Int)] = []
    for m in mods where m.installed && m.name != name {
      let n = m.files.reduce(0) { $0 + (mine.contains($1.lowercased()) ? 1 : 0) }
      if n > 0 { out.append((mod: m.name, count: n)) }
    }
    return out
  }
  func install(_ name: String) {
    guard let dataDir, let src = folder(of: name), let backupDir,
      let m = mods.first(where: { $0.name == name }), !m.installed
    else { return }
    let backup = backupDir.appendingPathComponent(name)
    busy = "Installing"
    busyItem = name
    step = 0
    steps = 0
    Task {
      let r = await Task.detached { () -> (done: [String], backed: [String], error: String?) in
        let fm = FileManager.default
        var done: [String] = []
        var backed: [String] = []
        do {
          for rel in Archive.files(under: src) where Library.installable(rel) {
            let from = src.appendingPathComponent(rel)
            let to = dataDir.appendingPathComponent(rel)
            try fm.createDirectory(
              at: to.deletingLastPathComponent(), withIntermediateDirectories: true)
            if fm.fileExists(atPath: to.path) {
              let b = backup.appendingPathComponent(rel)
              try fm.createDirectory(
                at: b.deletingLastPathComponent(), withIntermediateDirectories: true)
              if fm.fileExists(atPath: b.path) {
                try fm.removeItem(at: to)
              } else {
                try fm.moveItem(at: to, to: b)
                backed.append(rel)
              }
            }
            try fm.copyItem(at: from, to: to)
            // dated now: the game only lets a loose file replace one in its archives when it is the newer
            try? fm.setAttributes([.modificationDate: Date()], ofItemAtPath: to.path)
            done.append(rel)
          }
        } catch { return (done, backed, error.localizedDescription) }
        return (done, backed, nil)
      }.value
      if let i = mods.firstIndex(where: { $0.name == name }) {
        mods[i].files = r.done
        mods[i].backedUp = r.backed
        mods[i].installed = !r.done.isEmpty
        mods[i].order = (mods.compactMap { $0.order }.max() ?? 0) + 1
        let plugins = r.done.filter {
          !$0.contains("/")
            && Archive.pluginExtensions.contains(($0 as NSString).pathExtension.lowercased())
        }
        mods[i].addedPlugins = addPlugins(plugins)
        let loose = r.done.contains {
          $0.lowercased().hasPrefix("textures/") || $0.lowercased().hasPrefix("meshes/")
        }
        if loose && archiveInvalidation { _ = ensureArchiveInvalidation() }
        save()
      }
      if let e = r.error {
        message =
          "Installing stopped partway: \(e) What was copied is recorded, so Uninstall takes it out again."
      }
      busy = nil
      busyItem = nil
    }
  }
  func uninstall(_ name: String) {
    guard let dataDir, let backupDir, let i = mods.firstIndex(where: { $0.name == name }),
      mods[i].installed
    else { return }
    let m = mods[i]
    // A file a mod installed later also put there is that mod's copy: it stays, and what this mod kept of the file
    // from before becomes what the later mod keeps. Otherwise this mod's copy goes and what it kept comes back
    // (the original, or the copy of a mod installed earlier).
    let mine = m.order ?? 0
    let backup = backupDir.appendingPathComponent(name)
    for rel in m.files {
      let at = dataDir.appendingPathComponent(rel)
      let kept = backup.appendingPathComponent(rel)
      let later = mods.filter {
        $0.installed && $0.name != name && ($0.order ?? 0) > mine
          && $0.files.contains { $0.lowercased() == rel.lowercased() }
      }.min { ($0.order ?? 0) < ($1.order ?? 0) }
      if let next = later {
        if m.backedUp.contains(rel), let j = mods.firstIndex(where: { $0.name == next.name }) {
          let theirs = backupDir.appendingPathComponent(next.name).appendingPathComponent(rel)
          try? fm.createDirectory(
            at: theirs.deletingLastPathComponent(), withIntermediateDirectories: true)
          try? fm.removeItem(at: theirs)  // their copy of this mod's file
          try? fm.moveItem(at: kept, to: theirs)
          if !mods[j].backedUp.contains(rel) { mods[j].backedUp.append(rel) }
        } else if let j = mods.firstIndex(where: { $0.name == next.name }) {
          // this mod brought the file: without it there is nothing for the later mod to put back
          try? fm.removeItem(
            at: backupDir.appendingPathComponent(next.name).appendingPathComponent(rel))
          mods[j].backedUp.removeAll { $0 == rel }
        }
        continue
      }
      try? fm.removeItem(at: at)
      if m.backedUp.contains(rel) { try? fm.moveItem(at: kept, to: at) }
      var dir = at.deletingLastPathComponent()  // folders this left empty go too
      while dir.standardizedFileURL.path != dataDir.standardizedFileURL.path,
        let c = try? fm.contentsOfDirectory(atPath: dir.path), c.isEmpty
      {
        try? fm.removeItem(at: dir)
        dir = dir.deletingLastPathComponent()
      }
    }
    if (try? fm.contentsOfDirectory(atPath: backup.path))?.isEmpty ?? false {
      try? fm.removeItem(at: backup)
    }
    removePlugins(m.addedPlugins)
    mods[i].installed = false
    mods[i].files = []
    mods[i].backedUp = []
    mods[i].addedPlugins = []
    save()
  }
  func remove(_ name: String) {
    if mods.first(where: { $0.name == name })?.installed == true { uninstall(name) }
    if let f = folder(of: name) { try? fm.trashItem(at: f, resultingItemURL: nil) }
    mods.removeAll { $0.name == name }
    save()
  }
  func reveal(_ name: String) {
    if let f = folder(of: name) { NSWorkspace.shared.activateFileViewerSelecting([f]) }
  }

  // MARK: plugins.txt and Fallout.ini

  private func readPlugins() -> [String]? {
    guard let s = try? String(contentsOf: pluginsTxt, encoding: .windowsCP1252) else { return nil }
    return s.replacingOccurrences(of: "\r", with: "").split(
      separator: "\n", omittingEmptySubsequences: true
    ).map(String.init)
  }
  private func writePlugins(_ lines: [String]) {
    try? fm.createDirectory(
      at: pluginsTxt.deletingLastPathComponent(), withIntermediateDirectories: true)
    try? (lines.joined(separator: "\r\n") + "\r\n").write(
      to: pluginsTxt, atomically: true, encoding: .windowsCP1252)
  }
  /// Adds plugin names to the game's list of active plugins; returns the ones that were not there yet.
  private func addPlugins(_ names: [String]) -> [String] {
    guard !names.isEmpty else { return [] }
    var lines: [String]
    if let l = readPlugins() {
      lines = l
    } else {  // no list yet: the game's own master files stay on
      lines = [
        "# This file is used by Fallout: New Vegas to keep track of your downloaded content.",
        "FalloutNV.esm",
      ]
      if let dataDir, let all = try? fm.contentsOfDirectory(atPath: dataDir.path) {
        for f in all.sorted()
        where f.lowercased().hasSuffix(".esm")
          && f.caseInsensitiveCompare("FalloutNV.esm") != .orderedSame
        { lines.append(f) }
      }
    }
    var added: [String] = []
    for n in names where !lines.contains(where: { $0.caseInsensitiveCompare(n) == .orderedSame }) {
      lines.append(n)
      added.append(n)
    }
    if !added.isEmpty {
      writePlugins(lines)
      reloadPlugins()
    }
    return added
  }
  private func removePlugins(_ names: [String]) {
    guard !names.isEmpty, var lines = readPlugins() else { return }
    lines.removeAll { l in names.contains { $0.caseInsensitiveCompare(l) == .orderedSame } }
    writePlugins(lines)
    reloadPlugins()
  }
  /// Loose textures and meshes only replace the game's own when Fallout.ini says so (bInvalidateOlderFiles=1).
  private func ensureArchiveInvalidation() -> Bool {
    let ini = supportDir.appendingPathComponent("My Games/FalloutNV/Fallout.ini")
    guard let s = try? String(contentsOf: ini, encoding: .windowsCP1252) else { return false }
    let nl = s.contains("\r\n") ? "\r\n" : "\n"
    var lines = s.components(separatedBy: nl)
    var found = false
    var changed = false
    for i in lines.indices where lines[i].lowercased().hasPrefix("binvalidateolderfiles=") {
      found = true
      if lines[i].trimmingCharacters(in: .whitespaces) != "bInvalidateOlderFiles=1" {
        lines[i] = "bInvalidateOlderFiles=1"
        changed = true
      }
    }
    if !found,
      let a = lines.firstIndex(where: {
        $0.trimmingCharacters(in: .whitespaces).lowercased() == "[archive]"
      })
    {
      lines.insert("bInvalidateOlderFiles=1", at: a + 1)
      changed = true
    }
    if changed {
      try? lines.joined(separator: nl).write(to: ini, atomically: true, encoding: .windowsCP1252)
    }
    return changed
  }
}

// MARK: distant LOD

/// Distant LOD made for the current load order by fnv-lodgen (the lodgen folder of this project), kept as a mod of
/// its own, "Generated LOD", and installed like any other: what it replaces comes back when it is uninstalled.
extension Library {
  static let lodModName = "Generated LOD"

  /// The generator: where FNV_LODGEN says, else the one build.sh puts inside this app.
  var lodTool: URL? {
    var places: [URL] = []
    if let e = ProcessInfo.processInfo.environment["FNV_LODGEN"], !e.isEmpty {
      places.append(URL(fileURLWithPath: e))
    }
    if let r = Bundle.main.resourceURL { places.append(r.appendingPathComponent("fnv-lodgen")) }
    return places.first { FileManager.default.isExecutableFile(atPath: $0.path) }
  }

  func generateLOD() {
    guard let dataDir, let modsDir else { return }
    guard let tool = lodTool else {
      message =
        "The LOD generator (fnv-lodgen) isn't in this app. Run build.sh again: it builds the generator and puts it in."
      return
    }
    let name = Library.lodModName
    // its own old files are not what the new ones should be made from
    if mods.first(where: { $0.name == name })?.installed == true { uninstall(name) }
    let staging = modsDir.appendingPathComponent(".staging-lod-\(UUID().uuidString)")
    let plugins = pluginsFile
    busy = "Generating LOD"
    busyItem = "for the current load order"
    step = 0
    steps = 0
    Task {
      let r = await Task.detached { () -> (ok: Bool, text: String) in
        let p = Process()
        p.executableURL = tool
        var args = ["--data", dataDir.path, "--out", staging.path]
        if FileManager.default.fileExists(atPath: plugins.path) {
          args += ["--plugins", plugins.path]
        }
        p.arguments = args
        let pipe = Pipe()
        p.standardOutput = pipe
        p.standardError = pipe
        do { try p.run() } catch { return (false, error.localizedDescription) }
        let out = String(decoding: pipe.fileHandleForReading.readDataToEndOfFile(), as: UTF8.self)
        p.waitUntilExit()
        return (p.terminationStatus == 0, out)
      }.value
      let lines = r.text.split(separator: "\n").map(String.init)
      let made = !Archive.files(under: staging).isEmpty
      if r.ok && made {
        let dest = modsDir.appendingPathComponent(name)
        try? fm.removeItem(at: dest)
        do {
          try fm.moveItem(at: staging, to: dest)
          busy = nil
          busyItem = nil
          load()
          if let i = mods.firstIndex(where: { $0.name == name }) {
            let day = Date().formatted(date: .abbreviated, time: .shortened)
            mods[i].notes = [
              "Made by Generate LOD on \(day) for the load order of that moment. "
                + "Make it again after adding, removing or reordering mods that change the world."
            ]
            save()
          }
          install(name)
          message = "Distant LOD made and installed. " + (lines.last ?? "")
          return
        } catch {
          message = "The LOD was made but couldn't be put in the Mods folder: \(error.localizedDescription)"
        }
      } else {
        try? fm.removeItem(at: staging)
        let tail = lines.suffix(6).joined(separator: "\n")
        message =
          r.ok
          ? "The generator found nothing to make LOD from.\n\(tail)"
          : "The LOD generator stopped with an error:\n\(tail)"
      }
      busy = nil
      busyItem = nil
    }
  }
}

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Braden Bowdish
// Unpacking a mod and finding the folder inside it that corresponds to the game's Data folder.
import Foundation

enum ArchiveError: LocalizedError {
  case extractFailed(String)
  var errorDescription: String? {
    switch self {
    case .extractFailed(let m): return "The archive could not be unpacked. \(m)"
    }
  }
}

enum Archive {
  /// "fomod": the old Nexus Mod Manager package, a 7z or zip archive under another name.
  static let archiveExtensions: Set<String> = [
    "7z", "zip", "rar", "tar", "gz", "tgz", "bz2", "xz", "fomod",
  ]
  static let pluginExtensions: Set<String> = ["esp", "esm"]
  /// Files at the top of a mod that are about it, not part of it.
  static let documentExtensions: Set<String> = [
    "txt", "md", "pdf", "url", "html", "htm", "rtf", "jpg", "jpeg", "png", "docx",
  ]
  /// Folders the game looks for directly under Data.
  static let dataFolders: Set<String> = [
    "textures", "meshes", "menus", "sound", "music", "video", "shaders", "scripts", "nvse",
    "config", "uio",
    "strings", "interface", "lodsettings", "facegen", "trees", "materials", "fonts", "distantlod",
    "vis", "lod",
  ]

  static func isArchive(_ url: URL) -> Bool {
    archiveExtensions.contains(url.pathExtension.lowercased())
  }

  /// Unpacks with the system's bsdtar (libarchive), which reads 7z, zip and rar.
  static func extract(_ archive: URL, to dest: URL) throws {
    try FileManager.default.createDirectory(at: dest, withIntermediateDirectories: true)
    let p = Process()
    p.executableURL = URL(fileURLWithPath: "/usr/bin/tar")
    p.arguments = ["-xf", archive.path, "-C", dest.path]
    let err = Pipe()
    p.standardError = err
    p.standardOutput = Pipe()
    try p.run()
    let data = err.fileHandleForReading.readDataToEndOfFile()
    p.waitUntilExit()
    if p.terminationStatus != 0 {
      let text =
        String(data: data, encoding: .utf8)?.trimmingCharacters(in: .whitespacesAndNewlines) ?? ""
      throw ArchiveError.extractFailed(String(text.suffix(300)))
    }
  }

  private static func children(_ dir: URL) -> [URL] {
    (try? FileManager.default.contentsOfDirectory(
      at: dir, includingPropertiesForKeys: [.isDirectoryKey],
      options: [.skipsHiddenFiles])) ?? []
  }
  static func isDirectory(_ url: URL) -> Bool {
    (try? url.resourceValues(forKeys: [.isDirectoryKey]).isDirectory) ?? false
  }

  /// Whether a folder looks like the game's Data folder: it holds a plugin or archive, or a folder the game knows.
  static func looksLikeData(_ dir: URL) -> Bool {
    for c in children(dir) {
      let name = c.lastPathComponent.lowercased()
      if isDirectory(c) {
        if dataFolders.contains(name) { return true }
      } else if pluginExtensions.contains(c.pathExtension.lowercased())
        || c.pathExtension.lowercased() == "bsa"
      {
        return true
      }
    }
    return false
  }

  /// The folders inside an unpacked mod that correspond to Data, shallowest first. One result is the usual case;
  /// several mean the mod ships options side by side ("00 Core", "01 Optional", ...).
  static func dataRoots(in top: URL) -> [URL] {
    var level = [top]
    for _ in 0..<5 {
      var found: [URL] = []
      var next: [URL] = []
      for dir in level {
        if dir.lastPathComponent.lowercased() == "data" && dir != top && !children(dir).isEmpty {
          found.append(dir)
          continue
        }
        if looksLikeData(dir) {
          found.append(dir)
          continue
        }
        for c in children(dir) where isDirectory(c) && c.lastPathComponent.lowercased() != "fomod" {
          next.append(c)
        }
      }
      if !found.isEmpty {
        return found.sorted {
          $0.lastPathComponent.localizedStandardCompare($1.lastPathComponent) == .orderedAscending
        }
      }
      if next.isEmpty { break }
      level = next
    }
    return []
  }

  /// A Data subfolder dropped on its own ("Textures", "nvse"): its name, which is part of the path its files go to.
  static func dataFolderName(_ dir: URL) -> String? {
    let n = dir.lastPathComponent
    return dataFolders.contains(n.lowercased()) ? n : nil
  }

  /// A folder that holds several mods side by side, as one gathered from a Windows game folder does: a Data folder
  /// or loose Data subfolders next to mods' own folders. Taken as one mod, the mods' folders would end up inside
  /// Data. Its items, each to be added on its own: its folders and the archives in it. Nil for an ordinary mod.
  static func collectionItems(in top: URL) -> [URL]? {
    guard dataFolderName(top) == nil, top.lastPathComponent.lowercased() != "data", looksLikeData(top) else {
      return nil
    }
    let dirs = children(top).filter { isDirectory($0) && $0.lastPathComponent.lowercased() != "fomod" }
    let mods = dirs.filter {
      let n = $0.lastPathComponent.lowercased()
      return !dataFolders.contains(n) && (n == "data" || !dataRoots(in: $0).isEmpty || !archives(in: $0).isEmpty)
    }
    guard mods.count >= 2 else { return nil }
    return (dirs + archives(in: top)).sorted {
      $0.lastPathComponent.localizedStandardCompare($1.lastPathComponent) == .orderedAscending
    }
  }

  /// Archives lying directly in a folder (a download that is itself a set of archives, such as a pack in parts).
  static func archives(in dir: URL) -> [URL] {
    children(dir).filter { !isDirectory($0) && isArchive($0) }
      .sorted {
        $0.lastPathComponent.localizedStandardCompare($1.lastPathComponent) == .orderedAscending
      }
  }

  /// Every file under a folder, as paths relative to it.
  static func files(under root: URL) -> [String] {
    guard
      let e = FileManager.default.enumerator(
        at: root, includingPropertiesForKeys: [.isRegularFileKey],
        options: [.skipsHiddenFiles])
    else { return [] }
    var out: [String] = []
    let base = root.standardizedFileURL.path
    for case let f as URL in e {
      guard (try? f.resourceValues(forKeys: [.isRegularFileKey]).isRegularFile) == true else {
        continue
      }
      let p = f.standardizedFileURL.path
      if p.hasPrefix(base + "/") { out.append(String(p.dropFirst(base.count + 1))) }
    }
    return out.sorted()
  }
}

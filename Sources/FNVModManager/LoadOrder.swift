// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Braden Bowdish
// The load order: which plugins in Data are on, and in what order the game loads them.
// The game loads masters (.esm) and then plugins (.esp), each group by file date; plugins.txt (in the port's settings
// folder, FalloutNV/plugins.txt) lists the ones that are on. Every change here is written at once: plugins.txt, and
// ascending dates on the files in the order shown, as the Windows mod managers do.
import SwiftUI

struct Plugin: Identifiable, Equatable {
    var name: String
    var master: Bool
    var active: Bool
    var status = ""      // "Official", or from the port: Ready, Partial, Not yet
    var report = ""
    var id: String { name }
    var isGame: Bool { name.caseInsensitiveCompare("FalloutNV.esm") == .orderedSame }
}

extension Library {
    static let official: Set<String> = ["falloutnv.esm", "deadmoney.esm", "honesthearts.esm", "oldworldblues.esm", "lonesomeroad.esm",
                                        "gunrunnersarsenal.esm", "classicpack.esm", "mercenarypack.esm", "tribalpack.esm", "caravanpack.esm"]

    /// The plugins in Data, in load order, and which of them plugins.txt turns on.
    func reloadPlugins() {
        guard let dataDir else { plugins = []; return }
        let fm = FileManager.default
        var all: [(Plugin, Date)] = []
        for f in (try? fm.contentsOfDirectory(atPath: dataDir.path)) ?? [] {
            let ext = (f as NSString).pathExtension.lowercased()
            guard ext == "esm" || ext == "esp" else { continue }
            let date = (try? fm.attributesOfItem(atPath: dataDir.appendingPathComponent(f).path))?[.modificationDate] as? Date ?? .distantPast
            all.append((Plugin(name: f, master: ext == "esm", active: false), date))
        }
        all.sort { a, b in
            if a.0.master != b.0.master { return a.0.master }
            if a.0.isGame != b.0.isGame { return a.0.isGame }
            return a.1 < b.1
        }
        let listed = pluginLines()
        let on = Set((listed ?? []).map { $0.lowercased() })
        let old = Dictionary(plugins.map { ($0.name, $0) }, uniquingKeysWith: { a, _ in a })
        plugins = all.map { p, _ in
            var p = p
            p.active = p.isGame || (listed != nil ? on.contains(p.name.lowercased()) : p.master)   // no list yet: masters on
            if Library.official.contains(p.name.lowercased()) { p.status = "Official"; p.report = "Part of the game." }
            else if let o = old[p.name] { p.status = o.status; p.report = o.report }
            return p
        }
        checkCompatibility()
    }

    func setActive(_ name: String, _ on: Bool) {
        guard let i = plugins.firstIndex(where: { $0.name == name }), !plugins[i].isGame else { return }
        plugins[i].active = on
        saveLoadOrder()
    }
    func setAllActive(_ on: Bool) {
        for i in plugins.indices { plugins[i].active = on || plugins[i].isGame }
        saveLoadOrder()
    }
    func canMove(_ name: String, by d: Int) -> Bool {
        guard let i = plugins.firstIndex(where: { $0.name == name }) else { return false }
        let to = i + d
        return to >= 0 && to < plugins.count && plugins[i].master == plugins[to].master   // masters always load first
            && !plugins[i].isGame && !plugins[to].isGame                                   // and FalloutNV.esm before them
    }
    func move(_ name: String, by d: Int) {
        guard canMove(name, by: d), let i = plugins.firstIndex(where: { $0.name == name }) else { return }
        plugins.swapAt(i, i + d)
        saveLoadOrder()
    }

    /// plugins.txt and the files' dates, from the list as shown. The list as it was stays next to it (plugins.prev.txt).
    func saveLoadOrder() {
        guard let dataDir else { return }
        let fm = FileManager.default
        var lines = ["# This file is used by Fallout: New Vegas to keep track of your downloaded content."]
        let base = Date(timeIntervalSince1970: 1_224_000_000)   // October 2008, one minute apart in load order
        for (i, p) in plugins.enumerated() {
            if p.active { lines.append(p.name) }
            try? fm.setAttributes([.modificationDate: base.addingTimeInterval(60 * Double(i))], ofItemAtPath: dataDir.appendingPathComponent(p.name).path)
        }
        let text = lines.joined(separator: "\r\n") + "\r\n"
        let file = pluginsFile
        try? fm.createDirectory(at: file.deletingLastPathComponent(), withIntermediateDirectories: true)
        if let old = try? String(contentsOf: file, encoding: .windowsCP1252), old != text {
            try? old.write(to: file.deletingLastPathComponent().appendingPathComponent("plugins.prev.txt"), atomically: true, encoding: .windowsCP1252)
        }
        do { try text.write(to: file, atomically: true, encoding: .windowsCP1252) }
        catch { message = "The load order could not be saved: \(error.localizedDescription)" }
    }

    /// "Works here": what each mod's scripts need from the script extenders, against what the port has. The port
    /// itself answers (it is run with FNV_COMPAT_REPORT set and writes a report); without it the column stays empty.
    func checkCompatibility() {
        guard let exe = portExecutable, let gameDir, FileManager.default.isExecutableFile(atPath: exe.path) else { return }
        let out = FileManager.default.temporaryDirectory.appendingPathComponent("fnv-compat-\(UUID().uuidString).txt")
        let game = gameDir.path
        Task.detached {
            let p = Process()
            p.executableURL = exe
            var env = ProcessInfo.processInfo.environment
            env["FNV_COMPAT_REPORT"] = out.path; env["FNV_GAME_DIR"] = game; env["RT_NO_METAL_HUD"] = "1"
            p.environment = env
            p.standardOutput = FileHandle.nullDevice; p.standardError = FileHandle.nullDevice
            guard (try? p.run()) != nil else { return }
            p.waitUntilExit()
            guard let text = try? String(contentsOf: out, encoding: .utf8) else { return }
            try? FileManager.default.removeItem(at: out)
            var found: [String: (String, String)] = [:]
            var name: String?, status = "", body: [String] = []
            func flush() { if let n = name { found[n.lowercased()] = (status, body.joined(separator: "\n").trimmingCharacters(in: .whitespacesAndNewlines)) } }
            for line in text.components(separatedBy: "\n") {
                if line.hasPrefix("@@ ") {
                    flush()
                    let parts = line.dropFirst(3).components(separatedBy: "\t")
                    name = parts.first; status = parts.count > 1 ? parts[1] : ""; body = []
                } else { body.append(line) }
            }
            flush()
            let result = found
            await MainActor.run {
                for i in self.plugins.indices where !Library.official.contains(self.plugins[i].name.lowercased()) {
                    if let r = result[self.plugins[i].name.lowercased()] { self.plugins[i].status = r.0; self.plugins[i].report = r.1 }
                }
            }
        }
    }
}

struct LoadOrderView: View {
    @EnvironmentObject var library: Library
    @State private var selection: String?

    private var selected: Plugin? { library.plugins.first { $0.name == selection } }

    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            Table(library.plugins, selection: $selection) {
                TableColumn("") { p in
                    Toggle("", isOn: Binding(get: { p.active }, set: { library.setActive(p.name, $0) }))
                        .labelsHidden().disabled(p.isGame)
                }.width(24)
                TableColumn("Index") { p in
                    Text(String(format: "%02X", library.plugins.firstIndex(of: p) ?? 0)).monospacedDigit().foregroundStyle(.secondary)
                }.width(44)
                TableColumn("Plugin") { p in Text(p.name).lineLimit(1) }
                TableColumn("Works here") { p in
                    Text(p.status).foregroundStyle(p.status == "Not yet" ? Color.red : p.status == "Partial" ? Color.orange : Color.secondary)
                }.width(90)
            }
            HStack {
                Button("Move Up") { if let s = selection { library.move(s, by: -1) } }
                    .disabled(!(selection.map { library.canMove($0, by: -1) } ?? false))
                Button("Move Down") { if let s = selection { library.move(s, by: 1) } }
                    .disabled(!(selection.map { library.canMove($0, by: 1) } ?? false))
                Spacer()
                Button("Tick All") { library.setAllActive(true) }
                Button("Untick All") { library.setAllActive(false) }
            }
            GroupBox {
                ScrollView {
                    Text(selected.map { $0.report.isEmpty ? $0.name : "\($0.name)\n\($0.report)" } ?? "Select a plugin to see what it needs.")
                        .font(.system(.callout, design: .monospaced))
                        .frame(maxWidth: .infinity, alignment: .leading)
                        .textSelection(.enabled)
                }
                .frame(height: 110)
            }
            Text("Masters (.esm) load first, then plugins (.esp), in the order shown. Changes are saved as you make them."
                 + (library.portExecutable == nil ? " \"Works here\" is filled in when this app is opened from the game's settings window." : " \"Works here\": Ready, Partial or Not yet, from the script-extender commands the mod calls."))
                .font(.footnote).foregroundStyle(.secondary)
        }
        .padding()
        .onReceive(NotificationCenter.default.publisher(for: NSApplication.didBecomeActiveNotification)) { _ in library.reloadPlugins() }
    }
}

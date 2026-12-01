// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Braden Bowdish
import SwiftUI

struct ContentView: View {
  @EnvironmentObject var library: Library
  @State private var selection: String?
  @State private var confirmRemove = false
  @State private var page = Page.mods
  enum Page: String, CaseIterable {
    case mods = "Mods"
    case loadOrder = "Load Order"
  }

  private var selected: Mod? { library.mods.first { $0.name == selection } }

  var body: some View {
    Group {
      if library.gameDir == nil {
        needsGame
      } else {
        Group { if page == .mods { browser } else { LoadOrderView() } }
          .toolbar {
            ToolbarItem(placement: .principal) {
              Picker("", selection: $page) {
                ForEach(Page.allCases, id: \.self) { Text($0.rawValue) }
              }
              .pickerStyle(.segmented).labelsHidden()
            }
          }
      }
    }
    .alert(
      "FNV Mod Manager",
      isPresented: Binding(
        get: { library.message != nil }, set: { if !$0 { library.message = nil } })
    ) {
      Button("OK") { library.message = nil }
    } message: {
      Text(library.message ?? "")
    }
    .sheet(item: $library.pending) { _ in OptionsSheet().environmentObject(library) }
  }

  private var needsGame: some View {
    ContentUnavailableView {
      Label("Choose your game folder", systemImage: "folder")
    } description: {
      Text("The folder that holds FalloutNV.exe and Data.")
    } actions: {
      Button("Choose…") { library.chooseGameFolder() }
    }
  }

  private var browser: some View {
    NavigationSplitView {
      List(library.mods, selection: $selection) { mod in
        HStack {
          Image(systemName: mod.installed ? "checkmark.circle.fill" : "circle")
            .foregroundStyle(mod.installed ? Color.green : Color.secondary)
          Text(mod.name).lineLimit(1)
        }
        .tag(mod.name)
      }
      .navigationSplitViewColumnWidth(min: 220, ideal: 260)
      .overlay {
        if library.mods.isEmpty {
          ContentUnavailableView(
            "No mods yet", systemImage: "shippingbox",
            description: Text("Drop a 7z, zip or folder here, or use Add."))
        }
      }
    } detail: {
      if let b = library.busy {  // work in progress takes the place of the detail pane
        VStack(spacing: 12) {
          if library.steps > 1 {  // several archives or parts: which one of how many
            Text("\(b) \(library.step) of \(library.steps)").font(.title3).bold()
            ProgressView(value: Double(library.step - 1), total: Double(library.steps))
              .frame(maxWidth: 320)
          } else {
            ProgressView().controlSize(.large)
            Text(b).font(.title3).bold()
          }
          if let item = library.busyItem {
            Text(item).multilineTextAlignment(.center).foregroundStyle(.secondary)
          }
        }
        .padding(32)
        .frame(maxWidth: .infinity, maxHeight: .infinity)
      } else if let mod = selected {
        ModDetail(mod: mod)
      } else {
        ContentUnavailableView(
          "Select a mod", systemImage: "sidebar.left",
          description: Text("Drop mod archives or folders anywhere in this window to add them."))
      }
    }
    .dropDestination(for: URL.self) { urls, _ in
      library.add(urls)
      return true
    }
    .toolbar {
      ToolbarItemGroup {
        Button {
          library.pickAndAdd()
        } label: {
          Label("Add", systemImage: "plus")
        }
        .help("Add a mod from an archive or a folder")
        Button {
          library.generateLOD()
        } label: {
          Label("Generate LOD", systemImage: "mountain.2")
        }
        .help(
          "Make distant LOD (far buildings, pylons, roads) for the current load order and install it as the mod "
            + "\u{201C}Generated LOD\u{201D}"
        )
        .disabled(library.busy != nil)
        if let mod = selected {
          if mod.installed {
            Button {
              library.uninstall(mod.name)
            } label: {
              Label("Uninstall", systemImage: "arrow.uturn.backward")
            }
            .help("Take this mod's files out of the game")
          } else {
            Button {
              library.install(mod.name)
            } label: {
              Label("Install", systemImage: "arrow.down.to.line")
            }
            .help("Copy this mod's files into the game")
          }
          Button {
            library.reveal(mod.name)
          } label: {
            Label("Show in Finder", systemImage: "folder")
          }
          Button(role: .destructive) {
            confirmRemove = true
          } label: {
            Label("Remove", systemImage: "trash")
          }
          .help("Uninstall this mod and move its folder to the Trash")
        }
      }
    }
    .confirmationDialog("Remove \(selection ?? "this mod")?", isPresented: $confirmRemove) {
      Button("Remove", role: .destructive) {
        if let s = selection {
          library.remove(s)
          selection = nil
        }
      }
    } message: {
      Text("Its files are taken out of the game and its folder is moved to the Trash.")
    }
  }
}

struct ModDetail: View {
  @EnvironmentObject var library: Library
  let mod: Mod

  var body: some View {
    let files = library.libraryFiles(of: mod.name)
    let overlaps = mod.installed ? [] : library.overlaps(of: mod.name)
    VStack(alignment: .leading, spacing: 12) {
      HStack(alignment: .firstTextBaseline) {
        Text(mod.name).font(.title2).bold()
        Spacer()
        Text(mod.installed ? "Installed" : "Not installed")
          .foregroundStyle(mod.installed ? Color.green : Color.secondary)
        if mod.installed {
          Button("Uninstall") { library.uninstall(mod.name) }
            .controlSize(.large)
        } else {
          Button("Install") { library.install(mod.name) }
            .buttonStyle(.borderedProminent)
            .controlSize(.large)
            .keyboardShortcut(.defaultAction)
        }
      }
      Text(
        "\(files.count) files"
          + (mod.installed
            ? ", \(mod.files.count) in the game"
              + (mod.backedUp.isEmpty
                ? "" : " (\(mod.backedUp.count) replaced; the originals are kept)") : "")
      )
      .foregroundStyle(.secondary)
      // (a note older versions wrote for any .dll; the lines below say more)
      ForEach(mod.notes.filter { !$0.hasPrefix("Contains Windows plugin files") }, id: \.self) { n in
        Label(n, systemImage: "info.circle").foregroundStyle(.secondary)
      }
      let win = Library.windowsBinaries(files)
      if !win.provided.isEmpty {
        Label(
          "Windows plugins the port does itself: \(win.provided.joined(separator: ", ")). Their files stay out of the game.",
          systemImage: "checkmark.circle"
        )
        .foregroundStyle(.secondary)
      }
      if !win.missing.isEmpty {
        Label(
          "Windows-only files with no Mac version: \(win.missing.joined(separator: ", ")). They stay out of the game, and what the mod uses them for won't work.",
          systemImage: "exclamationmark.triangle"
        )
        .foregroundStyle(.orange)
      }
      ForEach(overlaps, id: \.mod) { o in
        Label(
          "\(o.count) of its files are already in the game from \(o.mod). Installing replaces them.",
          systemImage: "exclamationmark.triangle"
        )
        .foregroundStyle(.orange)
      }
      if !mod.addedPlugins.isEmpty {
        Label(
          "Turned on in the load order: " + mod.addedPlugins.joined(separator: ", "),
          systemImage: "list.bullet"
        )
        .foregroundStyle(.secondary)
      }
      List(files, id: \.self) { f in
        Text(f)
          .font(.system(.body, design: .monospaced))
          .foregroundStyle(Library.installable(f) ? .primary : .secondary)
          .lineLimit(1).truncationMode(.middle)
      }
      .listStyle(.bordered)
      Text("Greyed files (documents, installer data and Windows programs) are not copied into the game.")
        .font(.footnote).foregroundStyle(.secondary)
    }
    .padding()
  }
}

/// A mod that ships several folders, each laid out like Data: pick the ones to use.
struct OptionsSheet: View {
  @EnvironmentObject var library: Library

  var body: some View {
    VStack(alignment: .leading, spacing: 12) {
      Text("This mod has several parts").font(.headline)
      Text(
        "Tick the ones to use. They are combined in the order shown, later ones replacing earlier ones."
      )
      .foregroundStyle(.secondary)
      if let p = library.pending {
        List(p.options, id: \.self) { u in
          Toggle(
            u.lastPathComponent,
            isOn: Binding(
              get: { library.pending?.chosen.contains(u) ?? false },
              set: { on in
                if on {
                  library.pending?.chosen.insert(u)
                } else {
                  library.pending?.chosen.remove(u)
                }
              }))
        }
        .frame(minHeight: 180)
      }
      HStack {
        Spacer()
        Button("Cancel", role: .cancel) { library.cancelPending() }
        Button("Add") { library.confirmPending() }
          .keyboardShortcut(.defaultAction)
          .disabled(library.pending?.chosen.isEmpty ?? true)
      }
    }
    .padding(20)
    .frame(width: 460)
  }
}

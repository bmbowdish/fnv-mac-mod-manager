// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Braden Bowdish
// FNV Mod Manager: adds, installs and removes mods for the Mac port of Fallout: New Vegas.
import SwiftUI
import UniformTypeIdentifiers

/// Closing the window quits the app: there is nothing for it to do without one.
final class AppDelegate: NSObject, NSApplicationDelegate {
  func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool { true }
}

@main
struct FNVModManagerApp: App {
  @NSApplicationDelegateAdaptor(AppDelegate.self) private var appDelegate
  @StateObject private var library = Library()

  var body: some Scene {
    WindowGroup("FNV Mod Manager") {
      ContentView()
        .environmentObject(library)
        .frame(minWidth: 760, minHeight: 460)
    }
    .commands {
      CommandGroup(replacing: .newItem) {
        Button("Add Mod…") { library.pickAndAdd() }
          .keyboardShortcut("o")
          .disabled(library.gameDir == nil)
      }
    }
    Settings {
      SettingsView().environmentObject(library)
    }
  }
}

struct SettingsView: View {
  @EnvironmentObject var library: Library

  var body: some View {
    Form {
      LabeledContent("Game folder") {
        VStack(alignment: .leading, spacing: 6) {
          Text(library.gameDir?.path ?? "Not chosen")
            .foregroundStyle(library.gameDir == nil ? .secondary : .primary)
            .textSelection(.enabled)
          Button("Choose…") { library.chooseGameFolder() }
        }
      }
      Toggle(
        "Let loose textures and meshes replace the game's own", isOn: $library.archiveInvalidation)
      Text(
        "Sets bInvalidateOlderFiles in Fallout.ini when a mod with loose textures or meshes is installed."
      )
      .font(.footnote).foregroundStyle(.secondary)
    }
    .formStyle(.grouped)
    .frame(width: 520)
  }
}

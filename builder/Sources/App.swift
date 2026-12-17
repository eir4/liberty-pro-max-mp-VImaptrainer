// Liberty Pro Max Builder: drop your GTA IV in, get the Mac app out.

import SwiftUI
import UniformTypeIdentifiers

@main
enum Main {
  static func main() {
    // Builder --build GAME_FOLDER [--patch INSTALLER] [--radio FILE] runs without the
    // window, its log on stdout (for testing the kit); exit status 0 when
    // the app was installed.
    let args = CommandLine.arguments
    setvbuf(stdout, nil, _IOLBF, 0)  // the windowless modes' log, line by line
    if let i = args.firstIndex(of: "--snapshot"), i + 1 < args.count {  // the window as a PNG (layout checks)
      Task { @MainActor in
        let r = ImageRenderer(content: ContentView().environmentObject(Engine()).environmentObject(IOSEngine()).environmentObject(TerminalEngine()).frame(width: 620)
          .background(Color(nsColor: .windowBackgroundColor)))
        r.scale = 2
        if let img = r.nsImage, let tiff = img.tiffRepresentation,
           let png = NSBitmapImageRep(data: tiff)?.representation(using: .png, properties: [:]) {
          try? png.write(to: URL(fileURLWithPath: args[i + 1]))
        }
        exit(0)
      }
      dispatchMain()
    }
    if let i = args.firstIndex(of: "--build"), i + 1 < args.count {
      let patch = fileArgument("--patch", in: args)
      let radio = fileArgument("--radio", in: args)
      let fusionFix = fileArgument("--fusionfix", in: args)
      if args.contains("--fusionfix") && fusionFix == nil {
        print("Supply --fusionfix /path/to/GTAIV.EFLC.FusionFix.zip.")
        exit(2)
      }
      if args.contains("--radio") && radio == nil {
        print("Supply --radio data1.dat or --radio RADIO_RESTORATION.rpf.")
        exit(2)
      }
      let options = RadioOptions(postCut: args.contains("--radio-post-cut"),
                                 beta: args.contains("--radio-beta"), split: !args.contains("--radio-shared"))
      Task { @MainActor in
        exit(await Engine.headless(game: URL(fileURLWithPath: args[i + 1]),
                                   patch: patch, radio: radio, options: options, fusionFix: fusionFix))
      }
      dispatchMain()
    }
    BuilderApp.main()
  }

  private static func fileArgument(_ flag: String, in args: [String]) -> URL? {
    guard let index = args.firstIndex(of: flag), args.indices.contains(index + 1),
          !args[index + 1].hasPrefix("--") else { return nil }
    return URL(fileURLWithPath: args[index + 1])
  }
}

struct BuilderApp: App {
  @StateObject private var engine = Engine()
  @StateObject private var ios = IOSEngine()
  @StateObject private var terminal = TerminalEngine()

  var body: some Scene {
    Window("Liberty Pro Max Builder", id: "main") {
      ContentView()
        .environmentObject(engine)
        .environmentObject(ios)
        .environmentObject(terminal)
        .frame(width: 620)
        .fixedSize(horizontal: false, vertical: true)
    }
    .windowResizability(.contentSize)
  }
}

struct ContentView: View {
  @EnvironmentObject var engine: Engine
  @EnvironmentObject var ios: IOSEngine
  @EnvironmentObject var terminal: TerminalEngine
  @State private var showLog = false

  var body: some View {
    VStack(alignment: .leading, spacing: 18) {
      VStack(alignment: .leading, spacing: 4) {
        Text("Liberty Pro Max").font(.system(size: 26, weight: .bold))
        Text("Builds Grand Theft Auto IV for your Mac from your own copy of the game.")
          .foregroundStyle(.secondary)
      }

      Card(number: 1, title: "Your game", state: engine.game) {
        DropZone(text: "Drop the Grand Theft Auto IV folder (or GTAIV.exe) here",
                 symbol: "folder.badge.plus") { url in
          Task { await engine.setGame(url) }
        }
        if engine.needsPatch {
          patchControls
        }
      }
      .disabled(engine.building)

      Card(number: 2, title: "Apple's developer tools", state: engine.tools) {
        switch engine.tools {
        case .bad where !engine.toolsOutdated: Button("Install the Command Line Tools") { engine.installTools() }
        case .busy: Button("Open the installer again") { engine.installTools() }.controlSize(.small)
        default: EmptyView()
        }
      }

      Card(number: 3, title: "Radio Restoration", state: engine.restoreRadio ? engine.radioCheck : .none) {
        radioControls
      }
      .disabled(engine.building)

      Card(number: 4, title: "FusionFix data (optional)", state: .none) {
        DropZone(text: engine.fusionFixArchive?.lastPathComponent ?? "Choose the FusionFix 5.1.2 ZIP",
                 symbol: "archivebox", allowsDirectories: false) { engine.fusionFixArchive = $0 }
        if engine.fusionFixArchive != nil {
          Button("Remove archive") { engine.fusionFixArchive = nil }
        }
      }
      .disabled(engine.building)

      Card(number: 5, title: "App icon (optional)", state: .none) {
        DropZone(text: engine.customIcon?.lastPathComponent ?? "Choose a picture (1024×1024 PNG is best)",
                 symbol: "app.dashed", allowsDirectories: false) { engine.customIcon = $0 }
        if engine.customIcon != nil {
          Button("Use the standard icon") { engine.customIcon = nil }
        }
      }
      .disabled(engine.building || ios.running)

      Card(number: 6, title: "Mods", state: .none) {
        HStack {
          Text("Each folder in the mods folder is a mod; the Mac app reads it there, and the iPad and iPhone builds copy it over.")
            .font(.callout).foregroundStyle(.secondary)
          Spacer()
          Button("Open Mods Folder") { Engine.openModsFolder() }
        }
      }

      Divider()
      buildSection

      Divider()
      iosSection

      Divider()
      terminalSection
    }
    .padding(26)
  }

  private var patchControls: some View {
    VStack(alignment: .leading, spacing: 8) {
      Text("The Builder extracts GTAIV.exe 1.0.8.0 into a temporary folder.")
        .font(.callout)
      Link("Download Rockstar's GTA IV Patch 8 installer", destination: GameInput.patchURL)
      if GameInput.extractor == nil {
        Text(GameInput.missingExtractorMessage)
          .font(.callout)
      }
      DropZone(text: engine.patch?.lastPathComponent ?? "Drop the Patch 8 installer here",
               symbol: "archivebox", allowsDirectories: false) { url in
        engine.setPatch(url)
      }
    }
  }

  private var radioControls: some View {
    VStack(alignment: .leading, spacing: 8) {
      Toggle("Restore the radio", isOn: $engine.restoreRadio)
      if engine.restoreRadio {
        Link("Get the original Radio Restoration files", destination: RadioInput.releaseURL)
        DropZone(text: engine.radioInput?.source.lastPathComponent ?? "Drop data1.dat here",
                 symbol: "waveform", allowsDirectories: false) { url in
          engine.setRadio(url)
        }
        Text("If you already unpacked data1.dat, choose RADIO_RESTORATION.rpf.")
          .font(.caption)
          .foregroundStyle(.secondary)
        Picker("Base playlist", selection: $engine.radioOptions.postCut) {
          Text("Pre-cut").tag(false)
          Text("Pre-cut + post-cut Vladivostok").tag(true)
        }
        Toggle("Include restored beta songs", isOn: $engine.radioOptions.beta)
        Picker("Playlist mode", selection: $engine.radioOptions.split) {
          Text("Separate GTA IV and Episodes").tag(true)
          Text("Share GTA IV and Episodes playlists").tag(false)
        }
      }
    }
  }

  /// The commands to copy or run, and a place to see what they print.
  @ViewBuilder private var terminalSection: some View {
    Card(number: 8, title: "Terminal", state: .none) {
      VStack(alignment: .leading, spacing: 8) {
        Text("Copy a command into Terminal.app, or press Run to see it here. Fill in the two fields and they go into the commands.")
          .font(.callout).foregroundStyle(.secondary)
        TextField("Your GTA IV folder (…/Grand Theft Auto IV)", text: $terminal.game).textFieldStyle(.roundedBorder)
        TextField("Apple developer team ID (only for iPad / iPhone)", text: $terminal.team).textFieldStyle(.roundedBorder)
        ForEach(terminal.presets) { preset in
          VStack(alignment: .leading, spacing: 3) {
            HStack {
              Text(preset.title).font(.subheadline.weight(.semibold))
              Spacer()
              Button("Copy") { terminal.copy(preset.command) }
              Button("Run here") { terminal.run(preset.command) }.disabled(terminal.running)
              Button("In Terminal.app") { terminal.openInTerminal(preset.command) }
            }
            Text(preset.command)
              .font(.system(size: 11, design: .monospaced))
              .textSelection(.enabled)
              .padding(6)
              .frame(maxWidth: .infinity, alignment: .leading)
              .background(Color.secondary.opacity(0.12), in: RoundedRectangle(cornerRadius: 6))
          }
        }
        Text("Any other command").font(.subheadline.weight(.semibold))
        HStack {
          TextField("Paste a command", text: $terminal.command)
            .textFieldStyle(.roundedBorder)
            .font(.system(size: 12, design: .monospaced))
            .onSubmit { terminal.run(terminal.command) }
          Button("Run") { terminal.run(terminal.command) }.disabled(terminal.running)
        }
        HStack {
          if terminal.running { ProgressView().controlSize(.small) }
          Spacer()
          if terminal.running { Button("Stop") { terminal.stop() } }
          Button("Clear") { terminal.clear() }.disabled(terminal.output.isEmpty)
        }
        ScrollViewReader { proxy in
          ScrollView {
            Text(terminal.output.suffix(400).joined(separator: "\n"))
              .font(.system(size: 11, design: .monospaced))
              .frame(maxWidth: .infinity, alignment: .leading)
              .textSelection(.enabled)
            Color.clear.frame(height: 1).id("end")
          }
          .frame(height: 200)
          .padding(6)
          .background(Color.black.opacity(0.85), in: RoundedRectangle(cornerRadius: 6))
          .foregroundStyle(.white)
          .onChange(of: terminal.output.count) { _, _ in proxy.scrollTo("end") }
        }
        Text("A command that asks a question (a password, a sign-in) cannot be answered here: use In Terminal.app.")
          .font(.caption).foregroundStyle(.secondary)
      }
    }
  }

  /// iPad and iPhone, by cable: the build, the install, the game's files, the .ipa.
  @ViewBuilder private var iosSection: some View {
    Card(number: 7, title: "iPad or iPhone (optional)", state: ios.xcode) {
      VStack(alignment: .leading, spacing: 8) {
        Text("Builds the app, installs it over the cable (Lightning or USB-C), copies the game and your mods, and leaves an .ipa. Needs the Liberty Pro Max source folder (after ./install.sh once), Xcode, and a paid Apple developer account signed in to Xcode.")
          .font(.callout).foregroundStyle(.secondary)
        DropZone(text: ios.source?.path ?? "Drop the Liberty Pro Max source folder here",
                 symbol: "folder.badge.gearshape") { ios.setSource($0) }
        if case .bad(let message) = ios.sourceCheck { Text(message).font(.callout).foregroundStyle(.orange) }
        TextField("Apple developer team ID (Xcode › Settings › Accounts)", text: $ios.team)
          .textFieldStyle(.roundedBorder)
        HStack {
          Picker("Device", selection: $ios.selected) {
            if ios.devices.isEmpty { Text("No iPad or iPhone found: cable, unlocked, Developer Mode on").tag("") }
            ForEach(ios.devices) { Text($0.label).tag($0.udid) }
          }
          Button("Refresh") { Task { await ios.refresh() } }
        }
        Toggle("Leave the game's 15 GB alone (already copied)", isOn: $ios.skipGame)
        Toggle("Also rebuild the Mac app with the same mods", isOn: $ios.alsoMac)
        if ios.running {
          HStack {
            ProgressView().controlSize(.small)
            Text(ios.step).font(.callout).lineLimit(1)
            Spacer()
            Button("Stop") { ios.cancel() }
          }
        } else {
          HStack {
            if let failure = ios.failure {
              Label(failure, systemImage: "exclamationmark.triangle.fill")
                .foregroundStyle(.red).lineLimit(2).font(.callout)
            } else if let ipa = ios.ipa {
              Label("Installed. The .ipa: \(ipa.path)", systemImage: "checkmark.seal.fill")
                .foregroundStyle(.green).lineLimit(2).font(.callout)
              Button("Show .ipa") { NSWorkspace.shared.activateFileViewerSelecting([ipa]) }
            }
            Spacer()
            Button("Build for iPad / iPhone") { ios.build(icon: engine.customIcon) }
              .disabled(!ios.canBuild || engine.building)
          }
        }
        if !ios.log.isEmpty {
          DisclosureGroup("iPad and iPhone details") {
            ScrollView {
              Text(ios.log.suffix(200).joined(separator: "\n"))
                .font(.system(size: 11, design: .monospaced))
                .frame(maxWidth: .infinity, alignment: .leading)
                .textSelection(.enabled)
            }
            .frame(height: 160)
          }
          .font(.caption)
        }
      }
    }
  }

  @ViewBuilder private var buildSection: some View {
    if let app = engine.built {
      HStack(spacing: 10) {
        Image(systemName: "checkmark.seal.fill").foregroundStyle(.green).font(.title2)
        VStack(alignment: .leading) {
          Text("Liberty Pro Max is ready").font(.headline)
          Text(app.deletingLastPathComponent().path).font(.caption).foregroundStyle(.secondary)
          if engine.radioInstalled {
            Text("Radio Restoration installed").font(.caption).foregroundStyle(.secondary)
          }
          if let failure = engine.failure {
            Text(failure).font(.caption).foregroundStyle(.orange)
          }
        }
        Spacer()
        Button("Build again") { engine.again() }
        Button("Show in Finder") { NSWorkspace.shared.activateFileViewerSelecting([app]) }
        Button("Play") { NSWorkspace.shared.open(app) }.keyboardShortcut(.defaultAction)
      }
    } else if engine.building {
      VStack(alignment: .leading, spacing: 8) {
        Text(engine.step).font(.headline)
        if engine.progress >= 0 {
          ProgressView(value: engine.progress)
        } else {
          ProgressView().progressViewStyle(.linear)
        }
        Text("This takes 10 to 20 minutes. The Mac may get warm and loud.")
          .font(.caption).foregroundStyle(.secondary)
      }
    } else {
      HStack {
        if let failure = engine.failure {
          Label(failure.split(separator: "\n").first.map(String.init) ?? failure,
                systemImage: "exclamationmark.triangle.fill")
            .foregroundStyle(.red).lineLimit(2)
        } else {
          Text("The finished app goes to Applications.").foregroundStyle(.secondary)
        }
        Spacer()
        Button("Build Liberty Pro Max") { engine.build() }
          .keyboardShortcut(.defaultAction)
          .controlSize(.large)
          .disabled(!engine.canBuild)
      }
    }

    if !engine.log.isEmpty || engine.failure != nil {
      DisclosureGroup("Details", isExpanded: $showLog) {
        ScrollView {
          Text((engine.failure.map { [$0] } ?? []).joined() + "\n" + engine.log.suffix(200).joined(separator: "\n"))
            .font(.system(size: 11, design: .monospaced))
            .frame(maxWidth: .infinity, alignment: .leading)
            .textSelection(.enabled)
        }
        .frame(height: 160)
      }
      .font(.caption)
    }
  }
}

/// A numbered step with its state and its controls.
struct Card<Content: View>: View {
  let number: Int
  let title: String
  let state: Check
  @ViewBuilder let content: Content

  var body: some View {
    HStack(alignment: .top, spacing: 14) {
      ZStack {
        Circle().fill(color.opacity(0.18)).frame(width: 30, height: 30)
        if case .ok = state {
          Image(systemName: "checkmark").font(.system(size: 13, weight: .bold)).foregroundStyle(color)
        } else {
          Text("\(number)").font(.system(size: 14, weight: .semibold)).foregroundStyle(color)
        }
      }
      VStack(alignment: .leading, spacing: 8) {
        Text(title).font(.headline)
        switch state {
        case .none: EmptyView()
        case .busy(let s): HStack(spacing: 6) { ProgressView().controlSize(.small); Text(s).font(.callout) }
        case .ok(let s): Text(s).font(.callout).foregroundStyle(.secondary).lineLimit(2).truncationMode(.middle)
        case .bad(let s): Text(s).font(.callout).foregroundStyle(.orange)
        }
        content
      }
      Spacer(minLength: 0)
    }
  }

  private var color: Color {
    switch state {
    case .ok: return .green
    case .bad: return .orange
    default: return .accentColor
    }
  }
}

/// Takes a dropped file or folder, or one chosen with the button.
struct DropZone: View {
  let text: String
  let symbol: String
  var allowsDirectories = true
  let onURL: (URL) -> Void
  @State private var targeted = false

  var body: some View {
    HStack(spacing: 10) {
      Image(systemName: symbol).font(.title3).foregroundStyle(.secondary)
      Text(text).font(.callout).foregroundStyle(.secondary)
      Spacer()
      Button("Choose…") { choose() }
    }
    .padding(12)
    .background(RoundedRectangle(cornerRadius: 10)
      .strokeBorder(style: StrokeStyle(lineWidth: 1.5, dash: [6, 4]))
      .foregroundStyle(targeted ? Color.accentColor : Color.secondary.opacity(0.5)))
    .onDrop(of: [.fileURL], isTargeted: $targeted) { providers in
      guard let p = providers.first else { return false }
      _ = p.loadObject(ofClass: URL.self) { url, _ in
        if let url { DispatchQueue.main.async { onURL(url) } }
      }
      return true
    }
  }

  private func choose() {
    let panel = NSOpenPanel()
    panel.canChooseDirectories = allowsDirectories
    panel.canChooseFiles = true
    panel.allowsMultipleSelection = false
    if panel.runModal() == .OK, let url = panel.url { onURL(url) }
  }
}

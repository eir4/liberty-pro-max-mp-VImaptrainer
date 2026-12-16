// The iPad and iPhone side: builds the app for a device connected by cable
// (Lightning or USB-C), installs it, copies the game's files and the mods,
// and leaves the app as an .ipa. It drives rebuild.sh of the Liberty Pro Max
// source folder, so what it needs is what the script needs: that folder,
// Xcode, Homebrew's build tools (./install.sh once) and an Apple developer
// team. The Mac app itself is built without any of that (Engine).

import AppKit
import Foundation

struct IOSDevice: Identifiable, Hashable {
  let udid: String
  let name: String
  let model: String  // "iPad16,10", "iPhone13,4"
  var id: String { udid }
  var isPhone: Bool { model.hasPrefix("iPhone") }
  var label: String { "\(name) (\(model))" }
}

@MainActor
final class IOSEngine: ObservableObject {
  @Published var source: URL?  // the Liberty Pro Max source folder (rebuild.sh in it)
  @Published var sourceCheck: Check = .none
  @Published var team = ""
  @Published var xcode: Check = .none
  @Published var devices: [IOSDevice] = []
  @Published var selected = ""
  @Published var skipGame = false
  @Published var alsoMac = false
  @Published var running = false
  @Published var step = ""
  @Published var failure: String?
  @Published var ipa: URL?
  @Published var log: [String] = []
  private var task: Task<Void, Never>?

  init() {
    let d = UserDefaults.standard
    team = d.string(forKey: "AppleTeamID") ?? ""
    skipGame = d.bool(forKey: "IOSSkipGame")
    if let path = d.string(forKey: "LibertyProMaxSource") { setSource(URL(fileURLWithPath: path)) }
    Task { await refresh() }
  }

  var canBuild: Bool {
    if case .ok = sourceCheck, case .ok = xcode {
      return !running && !team.trimmingCharacters(in: .whitespaces).isEmpty && !selected.isEmpty
    }
    return false
  }

  func setSource(_ url: URL) {
    var folder = url
    if folder.lastPathComponent == "rebuild.sh" { folder = folder.deletingLastPathComponent() }
    let fm = FileManager.default
    if fm.fileExists(atPath: folder.appendingPathComponent("rebuild.sh").path),
       fm.fileExists(atPath: folder.appendingPathComponent("install-ios.sh").path) {
      source = folder
      sourceCheck = .ok(folder.path)
      UserDefaults.standard.set(folder.path, forKey: "LibertyProMaxSource")
    } else {
      source = nil
      sourceCheck = .bad("That is not the Liberty Pro Max source folder (no rebuild.sh in it).")
    }
  }

  /// Xcode (not only the Command Line Tools) and the cabled devices.
  func refresh() async {
    let dev = await Run.line("/usr/bin/xcode-select", ["-p"]) ?? ""
    if !dev.contains("Xcode.app") {
      xcode = .bad("Install Xcode from the App Store and open it once: the iPad and iPhone builds need it.")
      devices = []
      return
    }
    xcode = .ok("Xcode ready")
    let tmp = FileManager.default.temporaryDirectory.appendingPathComponent("devices-\(UUID().uuidString).json")
    defer { try? FileManager.default.removeItem(at: tmp) }
    let r = await Run.run("/usr/bin/xcrun", ["devicectl", "list", "devices", "--json-output", tmp.path])
    guard r.ok, let data = try? Data(contentsOf: tmp),
          let root = try? JSONSerialization.jsonObject(with: data) as? [String: Any],
          let result = root["result"] as? [String: Any],
          let list = result["devices"] as? [[String: Any]] else {
      devices = []
      return
    }
    devices = list.compactMap { d in
      let hw = d["hardwareProperties"] as? [String: Any] ?? [:]
      let props = d["deviceProperties"] as? [String: Any] ?? [:]
      let conn = d["connectionProperties"] as? [String: Any] ?? [:]
      guard let udid = hw["udid"] as? String, let model = hw["productType"] as? String,
            model.hasPrefix("iPad") || model.hasPrefix("iPhone"),
            (conn["tunnelState"] as? String) != "unavailable" else { return nil }
      return IOSDevice(udid: udid, name: props["name"] as? String ?? model, model: model)
    }
    if !devices.contains(where: { $0.udid == selected }) { selected = devices.first?.udid ?? "" }
  }

  private func note(_ line: String) {
    if let r = line.range(of: "==> ") { step = String(line[r.upperBound...]) }
    log.append(line)
    if log.count > 400 { log.removeFirst(log.count - 400) }
  }

  /// Builds for the selected device; `icon` is the player's own picture, if any.
  func build(icon: URL?) {
    guard canBuild, let source, let device = devices.first(where: { $0.udid == selected }) else { return }
    let teamID = team.trimmingCharacters(in: .whitespaces)
    UserDefaults.standard.set(teamID, forKey: "AppleTeamID")
    UserDefaults.standard.set(skipGame, forKey: "IOSSkipGame")
    running = true
    failure = nil
    ipa = nil
    log.removeAll()
    step = "Starting"
    var args = [source.appendingPathComponent("rebuild.sh").path,
                device.isPhone ? "--iphone" : "--ipad", "--device", device.udid]
    if alsoMac { args.append("--mac") }
    if skipGame { args.append("--no-game") }
    if let icon { args += ["--icon", icon.path] }
    // A window's own PATH has no Homebrew in it.
    let path = "/opt/homebrew/bin:/usr/local/bin:" + (ProcessInfo.processInfo.environment["PATH"] ?? "/usr/bin:/bin")
    task = Task {
      let status = await Run.stream("/bin/bash", args, cwd: source.path,
                                    env: ["APPLE_TEAM_ID": teamID, "PATH": path]) { line in
        Task { @MainActor in self.note(line) }
      }
      if Task.isCancelled {
        step = "Stopped"
      } else if status == 0 {
        step = "Done"
        let made = source.appendingPathComponent("out/apple/out/LibertyProMax.ipa")
        if FileManager.default.fileExists(atPath: made.path) { ipa = made }
      } else {
        failure = log.last(where: { $0.contains("error") }) ?? "The build stopped (status \(status)). See Details."
        step = "Stopped"
      }
      running = false
    }
  }

  func cancel() { task?.cancel() }
}

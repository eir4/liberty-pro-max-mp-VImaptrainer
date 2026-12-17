// A small terminal inside the Builder: the commands that matter, ready to
// copy or run, and a place to paste any other and see its output. It runs
// each command in a login shell (so Homebrew and Xcode's tools are found),
// with no keyboard input: anything that asks a question (a password, a
// sign-in) goes to Terminal.app with its own button.

import AppKit
import Foundation

struct TerminalPreset: Identifiable {
  let id: String
  let title: String
  let command: String
}

@MainActor
final class TerminalEngine: ObservableObject {
  @Published var game: String { didSet { UserDefaults.standard.set(game, forKey: "TerminalGameFolder") } }
  @Published var team = ""
  @Published var command = ""
  @Published var output: [String] = []
  @Published var running = false
  private var task: Task<Void, Never>?

  /// Where the source is cloned to (the folder the commands cd into).
  static let folder = "$HOME/liberty-pro-max"
  static let repo = "https://github.com/eir4/liberty-pro-max-mp-vimaptrainer"

  init() {
    game = UserDefaults.standard.string(forKey: "TerminalGameFolder") ?? ""
  }

  private func quoted(_ s: String) -> String { "'" + s.replacingOccurrences(of: "'", with: "'\\''") + "'" }

  private var gameArg: String { game.isEmpty ? "\"/path/to/Grand Theft Auto IV\"" : quoted(game) }
  private var teamArg: String { team.isEmpty ? "TEAM_ID" : quoted(team) }

  /// Fetch (or update) the source, in one go.
  private var getSource: String {
    "cd ~ && { [ -d liberty-pro-max/.git ] || git clone -b native-minimap \(Self.repo) liberty-pro-max; } && cd liberty-pro-max && git pull --ff-only"
  }

  var presets: [TerminalPreset] {
    let cd = "cd \"\(Self.folder)\""
    return [
      TerminalPreset(id: "first-mac", title: "First time: everything for the Mac",
                     command: "\(getSource) && ./install.sh \(gameArg)"),
      TerminalPreset(id: "first-ipad", title: "First time: Mac and iPad (by cable)",
                     command: "\(getSource) && ./install.sh \(gameArg) && ./install-ios.sh --ipad \(teamArg)"),
      TerminalPreset(id: "first-iphone", title: "First time: Mac and iPhone (by cable)",
                     command: "\(getSource) && ./install.sh \(gameArg) && ./install-ios.sh --iphone \(teamArg)"),
      TerminalPreset(id: "mac", title: "Rebuild the Mac app with the mods",
                     command: "\(cd) && git pull --ff-only && ./rebuild.sh --mac"),
      TerminalPreset(id: "ipad", title: "Rebuild the iPad app (keeps the game files)",
                     command: "\(cd) && git pull --ff-only && ./rebuild.sh --ipad --no-game"),
      TerminalPreset(id: "iphone", title: "Rebuild the iPhone app (keeps the game files)",
                     command: "\(cd) && git pull --ff-only && ./rebuild.sh --iphone --no-game"),
      TerminalPreset(id: "all", title: "Rebuild the Mac and the iPad",
                     command: "\(cd) && git pull --ff-only && ./rebuild.sh --mac --ipad --no-game"),
      TerminalPreset(id: "logs", title: "Show the game's log",
                     command: "tail -n 80 ~/Library/Logs/gtaiv.log"),
    ]
  }

  func copy(_ text: String) {
    NSPasteboard.general.clearContents()
    NSPasteboard.general.setString(text, forType: .string)
  }

  func run(_ text: String) {
    let cmd = text.trimmingCharacters(in: .whitespacesAndNewlines)
    guard !cmd.isEmpty, !running else { return }
    running = true
    output.append("$ " + cmd)
    let path = "/opt/homebrew/bin:/usr/local/bin:" + (ProcessInfo.processInfo.environment["PATH"] ?? "/usr/bin:/bin")
    task = Task {
      let status = await Run.stream("/bin/zsh", ["-lc", "exec </dev/null; " + cmd],
                                    cwd: NSHomeDirectory(), env: ["PATH": path]) { line in
        Task { @MainActor in self.add(line) }
      }
      add(Task.isCancelled ? "(stopped)" : "(exit status \(status))")
      running = false
    }
  }

  private func add(_ line: String) {
    output.append(line)
    if output.count > 2000 { output.removeFirst(output.count - 2000) }
  }

  func stop() { task?.cancel() }
  func clear() { output.removeAll() }

  /// For commands that ask something: Terminal.app, where they can be answered.
  func openInTerminal(_ text: String) {
    let cmd = text.trimmingCharacters(in: .whitespacesAndNewlines)
    guard !cmd.isEmpty else { return }
    let escaped = cmd.replacingOccurrences(of: "\\", with: "\\\\").replacingOccurrences(of: "\"", with: "\\\"")
    Task {
      _ = await Run.run("/usr/bin/osascript", ["-e", "tell application \"Terminal\" to activate",
                                               "-e", "tell application \"Terminal\" to do script \"\(escaped)\""])
    }
  }
}

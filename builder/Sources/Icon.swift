// A custom app icon: the player's own picture, as the Mac app's .icns (the
// iOS build takes the picture itself: tools/make_ios_icon.py --icon).

import AppKit
import Foundation

enum Icon {
  /// Writes `icns` from `picture`: centred, cropped square, 16 to 512
  /// points at 1x and 2x (sips and iconutil are part of macOS).
  static func makeICNS(from picture: URL, to icns: URL) async throws {
    guard let data = try? Data(contentsOf: picture), let rep = NSBitmapImageRep(data: data) else {
      throw Failure("\(picture.lastPathComponent) is not a picture the Mac can read.")
    }
    let side = min(rep.pixelsWide, rep.pixelsHigh)
    guard side >= 64 else { throw Failure("The icon picture is too small (\(side) pixels; 1024 is best).") }
    let fm = FileManager.default
    let dir = fm.temporaryDirectory.appendingPathComponent("icon-\(UUID().uuidString)", isDirectory: true)
    let iconset = dir.appendingPathComponent("AppIcon.iconset", isDirectory: true)
    try fm.createDirectory(at: iconset, withIntermediateDirectories: true)
    defer { try? fm.removeItem(at: dir) }
    let square = dir.appendingPathComponent("square.png")
    let crop = await Run.run("/usr/bin/sips", ["-s", "format", "png", "-c", "\(side)", "\(side)",
                                               picture.path, "--out", square.path])
    guard crop.ok else { throw Failure("Reading the icon picture failed:\n" + crop.output.suffix(500)) }
    for points in [16, 32, 128, 256, 512] {
      for scale in [1, 2] {
        let name = "icon_\(points)x\(points)" + (scale == 2 ? "@2x" : "") + ".png"
        let px = points * scale
        let r = await Run.run("/usr/bin/sips", ["-z", "\(px)", "\(px)", square.path,
                                                "--out", iconset.appendingPathComponent(name).path])
        guard r.ok else { throw Failure("Scaling the icon failed:\n" + r.output.suffix(500)) }
      }
    }
    let made = await Run.run("/usr/bin/iconutil", ["-c", "icns", iconset.path, "-o", icns.path])
    guard made.ok else { throw Failure("Making the icon failed:\n" + made.output.suffix(500)) }
  }
}

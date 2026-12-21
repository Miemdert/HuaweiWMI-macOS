import AppKit
import Foundation

guard CommandLine.arguments.count == 2 else {
    fputs("Usage: gen_icon <output.icns>\n", stderr)
    exit(1)
}

let outPath = CommandLine.arguments[1]
let fm = FileManager.default
let iconsetURL = URL(fileURLWithPath: "/tmp/HuaweiControl.iconset")
try? fm.removeItem(at: iconsetURL)
try fm.createDirectory(at: iconsetURL, withIntermediateDirectories: true)

func renderIcon(size: Int) -> Data {
    let s = CGFloat(size)
    let rep = NSBitmapImageRep(
        bitmapDataPlanes: nil,
        pixelsWide: size,
        pixelsHigh: size,
        bitsPerSample: 8,
        samplesPerPixel: 4,
        hasAlpha: true,
        isPlanar: false,
        colorSpaceName: .deviceRGB,
        bytesPerRow: 0,
        bitsPerPixel: 0
    )!
    rep.size = NSSize(width: s, height: s)

    NSGraphicsContext.saveGraphicsState()
    NSGraphicsContext.current = NSGraphicsContext(bitmapImageRep: rep)

    // macOS squircle background inset (~9.5% margin like native icons)
    let inset = s * 0.08
    let rect = NSRect(x: inset, y: inset, width: s - inset * 2, height: s - inset * 2)
    let radius = rect.width * 0.225
    let path = NSBezierPath(roundedRect: rect, xRadius: radius, yRadius: radius)

    // Deep slate / indigo gradient
    let grad = NSGradient(colors: [
        NSColor(calibratedRed: 0.12, green: 0.17, blue: 0.28, alpha: 1.0),
        NSColor(calibratedRed: 0.06, green: 0.09, blue: 0.16, alpha: 1.0),
    ])!
    grad.draw(in: path, angle: -90)

    // Subtle glowing border
    NSColor(calibratedRed: 0.35, green: 0.65, blue: 1.0, alpha: 0.28).setStroke()
    path.lineWidth = max(1.0, s * 0.018)
    path.stroke()

    // Inner stylized laptop silhouette
    let bodyW = rect.width * 0.62
    let bodyH = rect.height * 0.38
    let screenX = rect.midX - bodyW / 2
    let screenY = rect.midY - bodyH * 0.28
    let screenRect = NSRect(x: screenX, y: screenY, width: bodyW, height: bodyH)
    let screenPath = NSBezierPath(roundedRect: screenRect, xRadius: s * 0.035, yRadius: s * 0.035)
    NSColor(calibratedWhite: 1.0, alpha: 0.12).setFill()
    screenPath.fill()
    NSColor(calibratedWhite: 0.96, alpha: 0.92).setStroke()
    screenPath.lineWidth = max(1.0, s * 0.032)
    screenPath.stroke()

    // Laptop base bar
    let baseW = rect.width * 0.78
    let baseH = max(2.0, s * 0.042)
    let baseRect = NSRect(x: rect.midX - baseW / 2, y: screenY - baseH * 1.45, width: baseW, height: baseH)
    let basePath = NSBezierPath(roundedRect: baseRect, xRadius: baseH / 2, yRadius: baseH / 2)
    NSColor(calibratedWhite: 0.96, alpha: 0.92).setFill()
    basePath.fill()

    // Vivid cyan/red performance lightning bolt inside screen
    let bolt = NSBezierPath()
    let cx = screenRect.midX
    let cy = screenRect.midY
    let bh = screenRect.height * 0.68
    let bw = bh * 0.56
    bolt.move(to: NSPoint(x: cx + bw * 0.12, y: cy + bh * 0.50))
    bolt.line(to: NSPoint(x: cx - bw * 0.42, y: cy - bh * 0.04))
    bolt.line(to: NSPoint(x: cx - bw * 0.02, y: cy - bh * 0.04))
    bolt.line(to: NSPoint(x: cx - bw * 0.16, y: cy - bh * 0.50))
    bolt.line(to: NSPoint(x: cx + bw * 0.44, y: cy + bh * 0.08))
    bolt.line(to: NSPoint(x: cx + bw * 0.04, y: cy + bh * 0.08))
    bolt.close()

    let boltGrad = NSGradient(colors: [
        NSColor(calibratedRed: 0.25, green: 0.85, blue: 1.0, alpha: 1.0),
        NSColor(calibratedRed: 0.18, green: 0.52, blue: 1.0, alpha: 1.0),
    ])!
    boltGrad.draw(in: bolt, angle: -90)

    NSGraphicsContext.restoreGraphicsState()
    return rep.representation(using: .png, properties: [:])!
}

// Write Apple ICNS container directly (PNG-based chunks, zero iconutil dependency)
let chunks: [(String, Int)] = [
    ("icp4", 16),
    ("icp5", 32),
    ("ic11", 32),
    ("ic12", 64),
    ("ic07", 128),
    ("ic13", 256),
    ("ic08", 256),
    ("ic14", 512),
    ("ic09", 512),
    ("ic10", 1024),
]

var body = Data()
for (osType, px) in chunks {
    let png = renderIcon(size: px)
    body.append(contentsOf: osType.utf8)
    var lenBE = UInt32(png.count + 8).bigEndian
    withUnsafeBytes(of: &lenBE) { body.append(contentsOf: $0) }
    body.append(png)
}

var icns = Data()
icns.append(contentsOf: "icns".utf8)
var totalBE = UInt32(body.count + 8).bigEndian
withUnsafeBytes(of: &totalBE) { icns.append(contentsOf: $0) }
icns.append(body)

try icns.write(to: URL(fileURLWithPath: outPath))
try? fm.removeItem(at: iconsetURL)
exit(0)

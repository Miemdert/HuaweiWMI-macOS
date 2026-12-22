import AppKit
import Foundation
import IOKit.ps

final class AppDelegate: NSObject, NSApplicationDelegate, NSMenuDelegate {
    private var statusItem: NSStatusItem!
    private let menu = NSMenu()
    private let launchAgentID = "com.miendert.HuaweiControl"
    private let isRu: Bool = {
        let preferred = Locale.preferredLanguages.first ?? "en"
        return preferred.lowercased().hasPrefix("ru")
    }()

    struct BatteryStatus{
        let percentage: Int
        let isCharging: Bool
        let isPluggedIn: Bool
    }

    func getBatteryStatus() -> BatteryStatus? {
    guard let snapshot = IOPSCopyPowerSourcesInfo()?.takeRetainedValue(),
          let sources = IOPSCopyPowerSourcesList(snapshot)?.takeRetainedValue() as? [CFTypeRef] else {
        return nil
    }

    for source in sources {
        guard let info = IOPSGetPowerSourceDescription(snapshot, source)?.takeUnretainedValue() as? [String: Any],
              let type = info[kIOPSTypeKey] as? String,
              type == kIOPSInternalBatteryType else {
            continue
        }

        let current = info[kIOPSCurrentCapacityKey] as? Int ?? 0
        let max = info[kIOPSMaxCapacityKey] as? Int ?? 100
        let percentage = max > 0 ? (current * 100) / max : 0

        let isCharging = info[kIOPSIsChargingKey] as? Bool ?? false
        let powerState = info[kIOPSPowerSourceStateKey] as? String
        let isPluggedIn = (powerState == kIOPSACPowerValue)

        return BatteryStatus(percentage: percentage, isCharging: isCharging, isPluggedIn: isPluggedIn)
    }

    return nil // Desktop Mac without a battery
}

    private func L(_ en: String, _ ru: String) -> String {
        isRu ? ru : en
    }

    private var launchAgentURL: URL {
        FileManager.default.homeDirectoryForCurrentUser
            .appendingPathComponent("Library/LaunchAgents/\(launchAgentID).plist")
    }

    @MainActor
    func showPerformanceWarningAlert() {
        let alert = NSAlert()
        alert.alertStyle = .warning
        alert.messageText = L("Error occured while turning on performance mode","Произошла ошибка при включении режима производительности")
        alert.informativeText = L("The charger must be connected, and the battery charge level must be >20%.", "Зарядное устройство должно быть подключено и уровень заряда батареи должен быть >20%")
        alert.addButton(withTitle: L("Continue", "Продолжить"))
        alert.runModal()
    }

    private var isLaunchAtLoginEnabled: Bool {
        FileManager.default.fileExists(atPath: launchAgentURL.path)
    }

    private let cliPath: String = {
        let bundled = Bundle.main.bundlePath + "/Contents/MacOS/huawei-ctl"
        if FileManager.default.isExecutableFile(atPath: bundled) { return bundled }
        return "/usr/local/bin/huawei-ctl"
    }()

    private func runCLI(_ args: [String]) -> (Int32, String) {
        let p = Process()
        let pipe = Pipe()
        p.executableURL = URL(fileURLWithPath: cliPath)
        p.arguments = args
        p.standardOutput = pipe
        p.standardError = pipe
        do {
            try p.run()
            p.waitUntilExit()
            let data = pipe.fileHandleForReading.readDataToEndOfFile()
            return (p.terminationStatus, String(data: data, encoding: .utf8)?.trimmingCharacters(in: .whitespacesAndNewlines) ?? "")
        } catch {
            return (-1, error.localizedDescription)
        }
    }

    func applicationDidFinishLaunching(_ notification: Notification) {
        statusItem = NSStatusBar.system.statusItem(withLength: NSStatusItem.squareLength)
        if let btn = statusItem.button {
            if let img = NSImage(systemSymbolName: "laptopcomputer", accessibilityDescription: "Huawei Control") {
                img.isTemplate = true
                btn.image = img
            } else {
                btn.title = "HW"
            }
        }
        menu.delegate = self
        statusItem.menu = menu
        rebuildMenu()
    }

    func menuWillOpen(_ menu: NSMenu) {
        rebuildMenu()
    }

    private func tempDisplayName(_ key: String) -> String {
        switch key {
        case "cpu":  return "CPU"
        case "bat":  return L("Battery", "Батарея")
        case "cntc": return "VRM/NTC"
        case "tslo": return L("Board", "Плата")
        case "dntc": return L("Chassis", "Корпус")
        case "tntc": return L("Sensor TNTC", "Датчик TNTC")
        case "tp0c": return "TP0C"
        case "tp04": return "TP04"
        default:     return key.uppercased()
        }
    }

    private func rebuildMenu() {
        menu.removeAllItems()
        let (rc, out) = runCLI(["status"])
        if rc != 0 {
            let item = NSMenuItem(title: L("HuaweiWMI.kext is not loaded", "HuaweiWMI.kext не загружен"), action: nil, keyEquivalent: "")
            item.isEnabled = false
            menu.addItem(item)
            menu.addItem(.separator())
            let loginItem = NSMenuItem(title: L("Launch at Login", "Автозапуск при входе"), action: #selector(toggleLaunchAtLogin), keyEquivalent: "")
            loginItem.target = self
            loginItem.state = isLaunchAtLoginEnabled ? .on : .off
            menu.addItem(loginItem)
            menu.addItem(.separator())
            let quit = NSMenuItem(title: L("Quit", "Выход"), action: #selector(quitApp), keyEquivalent: "q")
            quit.target = self
            menu.addItem(quit)
            return
        }

        var perfOn = false
        var fnOn = false
        var battEnd = 100
        var fanLines: [String] = []
        var tempPairs: [(String, Int)] = []

        for line in out.components(separatedBy: "\n") {
            if line.hasPrefix("perf: ") { perfOn = line.hasSuffix("on") }
            else if line.hasPrefix("fnlock: ") { fnOn = line.hasSuffix("on") }
            else if line.hasPrefix("battery: ") {
                let parts = line.split(separator: " ")
                if parts.count >= 3, let e = Int(parts[2]) { battEnd = e }
            } else if line.hasPrefix("fan0: ") {
                fanLines.append(line.replacingOccurrences(of: "fan0: ", with: L("Fan 1: ", "Вентилятор 1: ")))
            } else if line.hasPrefix("fan1: ") {
                fanLines.append(line.replacingOccurrences(of: "fan1: ", with: L("Fan 2: ", "Вентилятор 2: ")))
            } else if line.hasPrefix("temp_") {
                let kv = line.dropFirst(5).components(separatedBy: ": ")
                if kv.count == 2, let deg = Int(kv[1].split(separator: " ").first ?? "") {
                    tempPairs.append((kv[0], deg))
                }
            }
        }

        let perfItem = NSMenuItem(title: L("Performance Mode (Fn+P)", "Производительный режим (Fn+P)"), action: #selector(togglePerf), keyEquivalent: "p")
        perfItem.target = self
        perfItem.state = perfOn ? .on : .off
        menu.addItem(perfItem)

        let fnItem = NSMenuItem(title: L("Fn Lock (F1–F12 primary)", "Fn Lock (F1–F12 без Fn)"), action: #selector(toggleFn), keyEquivalent: "f")
        fnItem.target = self
        fnItem.state = fnOn ? .on : .off
        menu.addItem(fnItem)

        menu.addItem(.separator())

        let battHeader = NSMenuItem(title: L("Charge Limit: \(battEnd)%", "Лимит заряда: \(battEnd)%"), action: nil, keyEquivalent: "")
        battHeader.isEnabled = false
        menu.addItem(battHeader)

        let presets: [(String, Int, Int)] = [
            (L("Office (40–70%)", "Офисный (40–70%)"), 40, 70),
            (L("Balanced (40–80%)", "Сбалансированный (40–80%)"), 40, 80),
            (L("Home (70–90%)", "Домашний (70–90%)"), 70, 90),
            (L("Maximum (0–100%)", "Максимум (0–100%)"), 0, 100),
        ]
        for (title, s, e) in presets {
            let item = NSMenuItem(title: title, action: #selector(setBatteryPreset(_:)), keyEquivalent: "")
            item.target = self
            item.representedObject = [s, e]
            if battEnd == e { item.state = .on }
            menu.addItem(item)
        }

        if !tempPairs.isEmpty || !fanLines.isEmpty {
            menu.addItem(.separator())
            for fanText in fanLines {
                let fanItem = NSMenuItem(title: fanText, action: nil, keyEquivalent: "")
                fanItem.isEnabled = false
                menu.addItem(fanItem)
            }
            if let cpu = tempPairs.first(where: { $0.0 == "cpu" }) {
                let bat = tempPairs.first(where: { $0.0 == "bat" })
                let summary = bat != nil
                    ? "CPU: \(cpu.1) °C  •  \(L("Battery", "Батарея")): \(bat!.1) °C"
                    : "CPU: \(cpu.1) °C"
                let summaryItem = NSMenuItem(title: summary, action: nil, keyEquivalent: "")
                let sub = NSMenu()
                for (k, v) in tempPairs {
                    let ti = NSMenuItem(title: "\(tempDisplayName(k)): \(v) °C", action: nil, keyEquivalent: "")
                    ti.isEnabled = false
                    sub.addItem(ti)
                }
                summaryItem.submenu = sub
                menu.addItem(summaryItem)
            }
        }

        menu.addItem(.separator())
        let loginItem = NSMenuItem(title: L("Launch at Login", "Автозапуск при входе"), action: #selector(toggleLaunchAtLogin), keyEquivalent: "")
        loginItem.target = self
        loginItem.state = isLaunchAtLoginEnabled ? .on : .off
        menu.addItem(loginItem)

        menu.addItem(.separator())
        let quit = NSMenuItem(title: L("Quit", "Выход"), action: #selector(quitApp), keyEquivalent: "q")
        quit.target = self
        menu.addItem(quit)
    }
@MainActor
    @objc private func togglePerf() { 
        let bat = getBatteryStatus()
        if let bat = bat, bat.isPluggedIn || bat.percentage >= 20 {
             _ = runCLI(["perf", "toggle"])
        } else {
            showPerformanceWarningAlert()
        }
     }
    @objc private func toggleFn() { _ = runCLI(["fnlock", "toggle"]) }
    @objc private func setBatteryPreset(_ sender: NSMenuItem) {
        if let vals = sender.representedObject as? [Int], vals.count == 2 {
            _ = runCLI(["battery", String(vals[0]), String(vals[1])])
        }
    }

    @objc private func toggleLaunchAtLogin() {
        let fm = FileManager.default
        if isLaunchAtLoginEnabled {
            try? fm.removeItem(at: launchAgentURL)
        } else {
            let dir = launchAgentURL.deletingLastPathComponent()
            try? fm.createDirectory(at: dir, withIntermediateDirectories: true)
            let execPath = Bundle.main.executablePath ?? (Bundle.main.bundlePath + "/Contents/MacOS/HuaweiControl")
            let plist: [String: Any] = [
                "Label": launchAgentID,
                "ProgramArguments": [execPath],
                "RunAtLoad": true,
                "KeepAlive": false,
                "ProcessType": "Interactive",
            ]
            if let data = try? PropertyListSerialization.data(fromPropertyList: plist, format: .xml, options: 0) {
                try? data.write(to: launchAgentURL, options: .atomic)
            }
        }
    }

    @objc private func quitApp() { NSApp.terminate(nil) }
}

let app = NSApplication.shared
let delegate = AppDelegate()
app.delegate = delegate
app.setActivationPolicy(.accessory)
app.run()

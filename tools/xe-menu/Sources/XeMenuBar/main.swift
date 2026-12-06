// XeMenuBar: personal menu-bar monitor for XePlus on Tiger Lake G4.
// CPU/RAM from Mach, GPU watts/clock from the non-root debug.xepm.sensors
// sysctl snapshot, XePlus version/flags from IORegistry, Metal by device
// enumeration, Vulkan by enumerating the first MoltenVK found on the system.
import Cocoa
import IOKit
import Metal

// MARK: - debug.xepm.sensors snapshot (56 bytes, kern_xepm.hpp SensorSnapshot)

struct SensorSample {
    var flags: UInt32 = 0
    var tjMaxC: Int32 = 100
    var pkgTempC: Int32 = 0
    var coreTempC: Int32 = 0
    var energyShift: UInt32 = 0
    var pkgEnergy: UInt32 = 0
    var iaEnergy: UInt32 = 0
    var gtEnergy: UInt32 = 0
    var gtReqMhz: UInt32 = 0
    var gtActMhz: UInt32 = 0
    var tsNs: UInt64 = 0
}

func readSensorData() -> Data? {
    var size = 56
    var buf = [UInt8](repeating: 0, count: 56)
    let rc = buf.withUnsafeMutableBufferPointer { ptr -> Int32 in
        sysctlbyname("debug.xepm.sensors", ptr.baseAddress, &size, nil, 0)
    }
    guard rc == 0, size == 56 else { return nil }
    return Data(buf)
}

func decodeSensor(_ data: Data) -> SensorSample {
    func u32(_ off: Int) -> UInt32 { data.withUnsafeBytes { $0.loadUnaligned(fromByteOffset: off, as: UInt32.self) } }
    func i32(_ off: Int) -> Int32 { data.withUnsafeBytes { $0.loadUnaligned(fromByteOffset: off, as: Int32.self) } }
    func u64(_ off: Int) -> UInt64 { data.withUnsafeBytes { $0.loadUnaligned(fromByteOffset: off, as: UInt64.self) } }
    var s = SensorSample()
    s.flags = u32(4)
    s.tjMaxC = i32(8)
    s.pkgTempC = i32(12)
    s.coreTempC = i32(16)
    s.energyShift = u32(20)
    s.pkgEnergy = u32(24)
    s.iaEnergy = u32(28)
    s.gtEnergy = u32(32)
    s.gtReqMhz = u32(36)
    s.gtActMhz = u32(44)
    s.tsNs = u64(48)
    return s
}

// MARK: - CPU / RAM from Mach

struct CpuTicks { var idle: UInt64 = 0; var total: UInt64 = 0 }

func readCpuTicks() -> CpuTicks? {
    var numCPUs: natural_t = 0
    var info: processor_info_array_t?
    var numInfo: mach_msg_type_number_t = 0
    let kr = host_processor_info(mach_host_self(), PROCESSOR_CPU_LOAD_INFO, &numCPUs, &info, &numInfo)
    guard kr == KERN_SUCCESS, let info else { return nil }
    defer {
        let bytes = vm_size_t(numInfo) * vm_size_t(MemoryLayout<integer_t>.size)
        vm_deallocate(mach_task_self_, vm_address_t(bitPattern: info), bytes)
    }
    var t = CpuTicks()
    // Stride comes from the kernel's own count. This kernel reports 4
    // states per CPU (user/system/idle/nice, idle at index 2, verified
    // against top); the classic 5-state layout puts idle at index 3.
    let per = Int(numCPUs) > 0 ? Int(numInfo) / Int(numCPUs) : 0
    guard per >= 4 else { return nil }
    let idleIndex = per == 4 ? 2 : 3
    for cpu in 0..<Int(numCPUs) {
        let b = cpu * per
        for i in 0..<per {
            let v = UInt64(UInt32(bitPattern: info[b + i]))
            t.total += v
            if i == idleIndex { t.idle += v }
        }
    }
    return t
}

func readRam() -> (usedBytes: Double, totalBytes: Double)? {
    var stats = vm_statistics64_data_t()
    var count = mach_msg_type_number_t(MemoryLayout<vm_statistics64_data_t>.size / MemoryLayout<integer_t>.size)
    let kr: kern_return_t = withUnsafeMutablePointer(to: &stats) { ptr in
        ptr.withMemoryRebound(to: integer_t.self, capacity: Int(count)) { raw in
            host_statistics64(mach_host_self(), HOST_VM_INFO64, raw, &count)
        }
    }
    guard kr == KERN_SUCCESS else { return nil }
    var totalInt = 0
    var size = MemoryLayout<Int>.size
    guard sysctlbyname("hw.memsize", &totalInt, &size, nil, 0) == 0, totalInt > 0 else { return nil }
    let total = Double(totalInt)
    let freeBytes = Double(stats.free_count + stats.speculative_count) * Double(vm_kernel_page_size)
    return (max(total - freeBytes, 0), total)
}

// MARK: - XePlus version / flags from IORegistry

func cfStringValue(_ ref: CFTypeRef?) -> String? {
    guard let ref else { return nil }
    let tid = CFGetTypeID(ref)
    if tid == CFBooleanGetTypeID() { return (ref as! NSNumber).boolValue ? "Yes" : "No" }
    if tid == CFStringGetTypeID() { return (ref as! CFString) as String }
    if tid == CFNumberGetTypeID() { return (ref as! NSNumber).stringValue }
    return nil
}

func registryProperty(_ entry: io_registry_entry_t, _ key: String) -> String? {
    guard let cfUnmanaged = IORegistryEntryCreateCFProperty(entry, key as CFString, kCFAllocatorDefault, 0) else { return nil }
    let cf = cfUnmanaged.takeRetainedValue() // ARC releases the +1 rule value
    return cfStringValue(cf)
}

func registryPropertySearch(_ entry: io_registry_entry_t, _ key: String) -> String? {
    let options: IOOptionBits = UInt32(kIORegistryIterateRecursively) | UInt32(kIORegistryIterateParents)
    guard let cf = IORegistryEntrySearchCFProperty(entry, kIOServicePlane, key as CFString, kCFAllocatorDefault, options) else { return nil }
    return cfStringValue(cf)
}

func xePlusService() -> io_service_t {
    // Kext resource services are not registered, so matching misses them;
    // the canonical path under IOResources finds the node directly.
    let byPath = IORegistryEntryFromPath(kIOMainPortDefault, "IOService:/IOResources/XePlus")
    if byPath != IO_OBJECT_NULL { return byPath }
    for name in ["XePlus", "com.tsuchinaka.XePlus"] {
        let matching = IOServiceMatching(name)
        let service = IOServiceGetMatchingService(kIOMainPortDefault, matching)
        if service != IO_OBJECT_NULL { return service }
    }
    return IO_OBJECT_NULL
}

// The kext resource node carries no CFBundleVersion, so read the loaded
// version from kmutil once (cached by the caller).
func loadedXePlusVersionViaKmutil() -> String? {
    let process = Process()
    process.executableURL = URL(fileURLWithPath: "/usr/bin/kmutil")
    process.arguments = ["showloaded"]
    let pipe = Pipe()
    process.standardOutput = pipe
    process.standardError = Pipe()
    guard (try? process.run()) != nil else { return nil }
    let data = pipe.fileHandleForReading.readDataToEndOfFile()
    process.waitUntilExit()
    guard let text = String(data: data, encoding: .utf8) else { return nil }
    for line in text.split(separator: "\n") where line.contains("com.tsuchinaka.XePlus") {
        if let open = line.firstIndex(of: "("), let close = line.lastIndex(of: ")"), open < close {
            return String(line[line.index(after: open)..<close])
        }
    }
    return nil
}

func readSysctlInt32(_ name: String) -> Int32? {
    var val: Int32 = 0
    var size = MemoryLayout<Int32>.size
    guard sysctlbyname(name, &val, &size, nil, 0) == 0 else { return nil }
    return val
}

func profileDisplayName(_ id: Int32) -> String {
    switch id {
    case 0: return "Balanced"
    case 1: return "Performance"
    case 2: return "Quiet (750 MHz / 15W)"
    case 3: return "GPU Focus"
    case -1: return "Custom"
    default: return "\(id)"
    }
}

func xePlusInfo() -> (version: String, flags: [String: String]) {
    var version = "not loaded"
    var flags: [String: String] = [:]
    let keys = ["TGLNoCCSReady", "TGLAutoHostSchedReady", "TGLResetDomainPollReady",
                "TGLGSYNCDisableReady", "TGLFenceKickReady",
                "TGLHostRPSReady", "TGLG4B0WorkaroundsReady", "TGLUnifiedMemReady"]
    let service = xePlusService()
    if service != IO_OBJECT_NULL {
        defer { IOObjectRelease(service) }
        if let v = registryProperty(service, "CFBundleVersion") { version = v }
    }
    // Readiness flags are booleans on the registry root entry.
    let root = IORegistryGetRootEntry(kIOMainPortDefault)
    if root != IO_OBJECT_NULL {
        defer { IOObjectRelease(root) }
        for key in keys { flags[key] = registryProperty(root, key) ?? "?" }
    }
    return (version, flags)
}

// MARK: - Vulkan probe (enumerate only, no instance creation)

final class VulkanProbe {
    private typealias EnumFn = @convention(c) (UnsafeMutablePointer<UInt32>) -> Int32
    private var enumFn: EnumFn?
    private(set) var source = ""
    private(set) var available = false

    init() {
        guard let path = Self.findMoltenVK() else { return }
        guard let handle = dlopen(path, RTLD_NOW) else { return }
        guard let sym = dlsym(handle, "vk_icdGetInstanceProcAddr") else { return }
        typealias GetProc = @convention(c) (OpaquePointer?, UnsafePointer<CChar>) -> OpaquePointer?
        let getProc = unsafeBitCast(sym, to: GetProc.self)
        guard let addr = getProc(nil, "vkEnumerateInstanceVersion") else { return }
        enumFn = unsafeBitCast(addr, to: EnumFn.self)
        source = Self.sourceLabel(path)
        available = true
    }

    func apiVersion() -> String? {
        guard let enumFn else { return nil }
        var api: UInt32 = 0
        guard enumFn(&api) == 0, api != 0 else { return nil }
        return "\(api >> 22).\((api >> 12) & 0x3ff).\(api & 0xfff)"
    }

    private static func findMoltenVK() -> String? {
        if let env = ProcessInfo.processInfo.environment["XE_VULKAN_LIB"],
           FileManager.default.fileExists(atPath: env) { return env }
        let direct = "/usr/local/lib/libMoltenVK.dylib"
        if FileManager.default.fileExists(atPath: direct) { return direct }
        guard let apps = try? FileManager.default.contentsOfDirectory(atPath: "/Applications") else { return nil }
        for app in apps.sorted() where app.hasSuffix(".app") {
            let p = "/Applications/\(app)/Contents/Frameworks/libMoltenVK.dylib"
            if FileManager.default.fileExists(atPath: p) { return p }
        }
        return nil
    }

    private static func sourceLabel(_ path: String) -> String {
        let parts = path.split(separator: "/")
        if let idx = parts.firstIndex(where: { $0.hasSuffix(".app") }) {
            return String(parts[idx]).replacingOccurrences(of: ".app", with: "")
        }
        return "system"
    }
}

// MARK: - App

@MainActor
final class AppDelegate: NSObject, NSApplicationDelegate {
    private var statusItem: NSStatusItem!
    private var popover: NSPopover!
    private var timer: Timer?
    private var labels: [String: NSTextField] = [:]
    private var prevTicks: CpuTicks?
    private var prevSensor: SensorSample?
    private var lastCpuText = "—"
    private var lastCpuCalc = Date.distantPast
    private let vulkan = VulkanProbe()
    private let metalDevice = MTLCreateSystemDefaultDevice()
    private static var cachedXePlusVersion: String?
    private var cachedStaticLoaded = false

    private static let flagShortNames: [(key: String, short: String)] = [
        ("TGLNoCCSReady", "NoCCS"),
        ("TGLAutoHostSchedReady", "Auto"),
        ("TGLResetDomainPollReady", "Reset"),
        ("TGLGSYNCDisableReady", "GSYNC"),
        ("TGLFenceKickReady", "Fence"),
        ("TGLHostRPSReady", "HostRPS"),
        ("TGLG4B0WorkaroundsReady", "B0"),
        ("TGLUnifiedMemReady", "Unified"),
    ]

    func applicationDidFinishLaunching(_ notification: Notification) {
        NSApp.setActivationPolicy(.prohibited)
        statusItem = NSStatusBar.system.statusItem(withLength: NSStatusItem.variableLength)
        if let button = statusItem.button {
            let icon = NSImage(systemSymbolName: "gauge.with.needle.33percent", accessibilityDescription: "XeMenuBar")
            icon?.isTemplate = true
            button.image = icon
            button.imagePosition = .imageLeading
            button.font = NSFont.monospacedDigitSystemFont(ofSize: 11.5, weight: .medium)
            button.title = "Xe…"
            button.action = #selector(togglePopover)
            button.target = self
        }
        popover = NSPopover()
        popover.contentViewController = makeContent()
        popover.behavior = .transient
        refresh()
        timer = Timer.scheduledTimer(withTimeInterval: 2.0, repeats: true) { [weak self] _ in
            Task { @MainActor in self?.refresh() }
        }
    }

    private static func makeSeparator() -> NSView {
        let v = NSView(frame: .zero)
        v.wantsLayer = true
        v.layer?.backgroundColor = NSColor.separatorColor.cgColor
        v.heightAnchor.constraint(equalToConstant: 1).isActive = true
        return v
    }

    private func makeContent() -> NSViewController {
        let vc = NSViewController()
        let root = NSStackView()
        root.orientation = .vertical
        root.alignment = .leading
        root.spacing = 5
        root.edgeInsets = NSEdgeInsets(top: 14, left: 16, bottom: 12, right: 16)

        let header = NSStackView()
        header.orientation = .horizontal
        header.spacing = 8
        if let icon = NSImage(systemSymbolName: "gauge.with.needle.33percent", accessibilityDescription: nil) {
            icon.isTemplate = true
            let imageView = NSImageView(image: icon)
            imageView.contentTintColor = .labelColor
            header.addArrangedSubview(imageView)
        }
        let title = NSTextField(labelWithString: "XeMenuBar · Tiger Lake G4")
        title.font = NSFont.boldSystemFont(ofSize: 14)
        header.addArrangedSubview(title)
        root.addArrangedSubview(header)
        root.addArrangedSubview(Self.makeSeparator())

        let rows: [(key: String, name: String)] = [
            ("cpu", "CPU"), ("ram", "RAM"), ("temps", "Temps"), ("power", "Power"),
            ("gt", "GPU"), ("profile", "Profile"), ("xeplus", "XePlus"), ("flags", "Flags"),
            ("metal", "Metal"), ("vulkan", "Vulkan"),
        ]
        for row in rows {
            let line = NSStackView()
            line.orientation = .horizontal
            line.spacing = 10
            line.alignment = .firstBaseline
            let name = NSTextField(labelWithString: row.name)
            name.font = NSFont.systemFont(ofSize: 11.5, weight: .semibold)
            name.textColor = .secondaryLabelColor
            name.widthAnchor.constraint(equalToConstant: 58).isActive = true
            let value = NSTextField(wrappingLabelWithString: "—")
            value.font = NSFont.monospacedDigitSystemFont(ofSize: 11.5, weight: .regular)
            value.maximumNumberOfLines = 0
            value.lineBreakMode = .byWordWrapping
            value.widthAnchor.constraint(equalToConstant: 298).isActive = true
            line.addArrangedSubview(name)
            line.addArrangedSubview(value)
            labels[row.key] = value
            root.addArrangedSubview(line)
        }

        root.addArrangedSubview(Self.makeSeparator())
        let footer = NSStackView()
        footer.orientation = .horizontal
        footer.alignment = .centerY
        footer.distribution = .fillEqually
        let spacer = NSView()
        footer.addArrangedSubview(spacer)
        let quit = NSButton(title: "Salir", target: self, action: #selector(quitApp))
        quit.bezelStyle = .rounded
        quit.font = NSFont.systemFont(ofSize: 11)
        footer.addArrangedSubview(quit)
        root.addArrangedSubview(footer)
        root.widthAnchor.constraint(equalToConstant: 400).isActive = true
        vc.view = root
        return vc
    }

    @objc private func togglePopover() {
        guard let button = statusItem.button else { return }
        if popover.isShown { popover.performClose(nil) }
        else {
            popover.show(relativeTo: button.bounds, of: button, preferredEdge: .minY)
            refresh(forceDetails: true)
        }
    }

    @objc private func quitApp() { NSApp.terminate(nil) }

    private func set(_ key: String, _ value: String) { labels[key]?.stringValue = value }

    private func loadStaticRowsOnce() {
        guard !cachedStaticLoaded else { return }
        cachedStaticLoaded = true
        let info = xePlusInfo()
        if Self.cachedXePlusVersion == nil { Self.cachedXePlusVersion = loadedXePlusVersionViaKmutil() }
        set("xeplus", "XePlus \(Self.cachedXePlusVersion ?? info.version)")
        let flagsText = Self.flagShortNames.map { f -> String in
            let v = info.flags[f.key] ?? "?"
            return "\(f.short) \(v == "Yes" ? "✓" : "✗")"
        }.joined(separator: " · ")
        set("flags", flagsText)
        if let device = metalDevice {
            set("metal", "\(device.name) · \(device.recommendedMaxWorkingSetSize / 1048576) MB")
        } else { set("metal", "no device") }
        if vulkan.available, let api = vulkan.apiVersion() {
            set("vulkan", "\(api) · MoltenVK via \(vulkan.source)")
        } else { set("vulkan", vulkan.available ? "enumerate failed" : "no MoltenVK found") }
    }

    private func refresh(forceDetails: Bool = false) {
        loadStaticRowsOnce()
        // CPU % (recomputed at most every 0.9 s so a popover open cannot
        // turn a sub-tick delta into a spurious 100%).
        let now = Date()
        if now.timeIntervalSince(lastCpuCalc) >= 0.9, let ticks = readCpuTicks() {
            if let prev = prevTicks, ticks.total > prev.total {
                let busy = Double(ticks.total - ticks.idle - (prev.total - prev.idle))
                let pct = min(max(busy / Double(ticks.total - prev.total) * 100, 0), 100)
                lastCpuText = String(format: "%.0f%%", pct)
            }
            prevTicks = ticks
            lastCpuCalc = now
        }
        let cpuText = lastCpuText
        let showDetails = forceDetails || popover.isShown

        // Sensors / GT (lightweight 56-byte sysctl needed for menu-bar title)
        var gtTitle = "CPU \(cpuText)"
        let sensorSample = readSensorData().map(decodeSensor)
        if let s = sensorSample, s.gtActMhz > 0 {
            gtTitle = "CPU \(cpuText) · \(s.gtActMhz)MHz"
        }
        statusItem.button?.title = gtTitle

        if !showDetails {
            if let s = sensorSample { prevSensor = s }
            return
        }

        set("cpu", cpuText)
        if let ram = readRam() {
            set("ram", String(format: "%.1f / %.0f GiB (%.0f%%)", ram.usedBytes / 1073741824, ram.totalBytes / 1073741824, ram.usedBytes / ram.totalBytes * 100))
        } else { set("ram", "—") }

        if let s = sensorSample {
            set("temps", "Pkg \(s.pkgTempC)° · Core \(s.coreTempC)° · TjMax \(s.tjMaxC)°C")
            var power = "—"
            if let p = prevSensor, s.energyShift > 0, s.tsNs > p.tsNs {
                let dt = Double(s.tsNs - p.tsNs) / 1e9
                let unit = 1.0 / Double(1 << s.energyShift)
                func watts(_ nowVal: UInt32, _ before: UInt32) -> Double { Double(nowVal &- before) * unit / dt }
                power = String(format: "Pkg %.2fW · CPU %.2fW · GPU %.2fW", watts(s.pkgEnergy, p.pkgEnergy), watts(s.iaEnergy, p.iaEnergy), watts(s.gtEnergy, p.gtEnergy))
            }
            set("power", power)
            prevSensor = s
            let capSuffix: String
            if let cap = readSysctlInt32("debug.xepm.gpu_max_mhz"), cap > 0 {
                capSuffix = " (cap \(cap) MHz)"
            } else {
                capSuffix = ""
            }
            if s.gtActMhz > 0 {
                set("gt", "req \(s.gtReqMhz) · act \(s.gtActMhz) MHz\(capSuffix)")
            } else {
                set("gt", "req \(s.gtReqMhz) MHz · act —\(capSuffix)")
            }
        } else {
            set("temps", "sensors unavailable")
            set("power", "—")
            set("gt", "—")
        }

        if let prof = readSysctlInt32("debug.xepm.profile") {
            set("profile", profileDisplayName(prof))
        } else {
            set("profile", "Balanced (legacy kext)")
        }
    }
}

MainActor.assumeIsolated {
    let delegate = AppDelegate()
    NSApplication.shared.delegate = delegate
    NSApplication.shared.run()
}

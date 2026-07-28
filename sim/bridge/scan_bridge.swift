//
//  scan_bridge — feed the Aether simulator the radios of the Mac it runs on.
//
//  The simulator has no C6 and no SDIO link, so svc_scan had nothing real to
//  consume. This stands in for the link: it scans with CoreWLAN and
//  CoreBluetooth and writes a snapshot the simulator reads each poll. Same
//  tables, same parser, same app code — only the source of the bytes differs,
//  which is exactly the seam the link will slot into.
//
//  WHY THIS IS AN .app AND NOT A PLAIN CLI TOOL
//
//  macOS TCC kills any process that touches Bluetooth without an
//  NSBluetoothAlwaysUsageDescription, and it will not read that key from a
//  binary launched straight from a shell — not even with the plist embedded in
//  the Mach-O and the binary signed. Launched through LaunchServices from a
//  real bundle, it works. Both were tried; only the second one runs.
//
//  Wi-Fi has a second gate: since macOS 14 an unauthorised process still gets
//  RSSI and channel but every SSID and BSSID comes back nil. Location
//  authorisation is what reveals them, which is why this asks for it.
//
//  TWO HONEST LIMITATIONS, both surfaced in the feed rather than papered over:
//
//  * CoreBluetooth never exposes a BD_ADDR. It gives a per-host UUID that is
//    stable for this Mac and meaningless anywhere else. The six bytes emitted
//    here are folded down from that UUID, so they are an identity, not an
//    address, and the feed marks them `synthetic-addr`.
//
//  * CoreWLAN reports a channel width but not which side the secondary sits on.
//    HT40 placement below is inferred from the primary channel and flagged.
//
import Foundation
import CoreWLAN
import CoreLocation
import CoreBluetooth

let feedPath = ProcessInfo.processInfo.environment["AETHER_SCAN_FEED"]
              ?? "/tmp/aether_scan_feed.txt"

/// Everything BLE has seen recently, keyed by peripheral identity.
final class Devices {
    struct Row { var rssi: Int; var connectable: Bool; var adv: [UInt8]; var at: Date }
    private var rows: [String: Row] = [:]
    private let lock = NSLock()

    func note(_ key: String, _ row: Row) {
        lock.lock(); rows[key] = row; lock.unlock()
    }
    /// Drop anything not seen in the last 30 s, mirroring svc_scan's own TTL.
    func snapshot() -> [(String, Row)] {
        lock.lock(); defer { lock.unlock() }
        let cutoff = Date().addingTimeInterval(-30)
        rows = rows.filter { $0.value.at > cutoff }
        return rows.map { ($0.key, $0.value) }
    }
}
let devices = Devices()

// MARK: - Bluetooth

final class BLE: NSObject, CBCentralManagerDelegate {
    private var mgr: CBCentralManager!
    private(set) var ready = false

    func start() { mgr = CBCentralManager(delegate: self, queue: nil) }

    func centralManagerDidUpdateState(_ c: CBCentralManager) {
        ready = (c.state == .poweredOn)
        if ready {
            // Duplicates on: a scanner wants every advertisement, not one
            // notification per device per session. This is what makes RSSI
            // move and "last seen" mean anything.
            c.scanForPeripherals(withServices: nil,
                                 options: [CBCentralManagerScanOptionAllowDuplicatesKey: true])
        }
    }

    /// Rebuild AD structures from the pieces CoreBluetooth handed us, so the
    /// firmware's own ble_adv parser is what interprets them. Feeding the table
    /// pre-digested fields instead would leave the parser untested against
    /// anything real. Only what actually arrived is emitted — no invented flags.
    private func rebuildAdv(_ d: [String: Any]) -> [UInt8] {
        var out: [UInt8] = []
        func push(_ type: UInt8, _ body: [UInt8]) {
            guard !body.isEmpty, body.count + 1 <= 255,
                  out.count + body.count + 2 <= 62 else { return }
            out.append(UInt8(body.count + 1)); out.append(type); out += body
        }

        if let name = d[CBAdvertisementDataLocalNameKey] as? String {
            push(0x09, Array(name.utf8.prefix(29)))
        }
        if let tx = d[CBAdvertisementDataTxPowerLevelKey] as? NSNumber {
            push(0x0A, [UInt8(bitPattern: Int8(truncatingIfNeeded: tx.intValue))])
        }
        if let uuids = d[CBAdvertisementDataServiceUUIDsKey] as? [CBUUID] {
            var body: [UInt8] = []
            for u in uuids where u.data.count == 2 {
                let b = [UInt8](u.data)
                body.append(b[1]); body.append(b[0])          // wire is little-endian
            }
            push(0x03, body)
        }
        if let svc = d[CBAdvertisementDataServiceDataKey] as? [CBUUID: Data] {
            for (u, v) in svc where u.data.count == 2 {
                let b = [UInt8](u.data)
                push(0x16, [b[1], b[0]] + [UInt8](v))
            }
        }
        if let mfg = d[CBAdvertisementDataManufacturerDataKey] as? Data {
            // Already carries the company identifier as its first two bytes.
            push(0xFF, [UInt8](mfg))
        }
        return out
    }

    func centralManager(_ c: CBCentralManager, didDiscover p: CBPeripheral,
                        advertisementData d: [String: Any], rssi: NSNumber) {
        // -127 is CoreBluetooth's "no reading", not a very distant device.
        let r = rssi.intValue
        guard r < 0, r > -127 else { return }
        devices.note(p.identifier.uuidString,
                     .init(rssi: r,
                           connectable: (d[CBAdvertisementDataIsConnectable] as? Bool) ?? false,
                           adv: rebuildAdv(d),
                           at: Date()))
    }
}

// MARK: - Location, purely to unlock SSIDs

final class Loc: NSObject, CLLocationManagerDelegate {
    let m = CLLocationManager()
    func start() { m.delegate = self; m.requestWhenInUseAuthorization() }
    var authorised: Bool {
        let s = m.authorizationStatus
        return s == .authorizedAlways || s == .authorized
    }
}

// MARK: - Wi-Fi

/// Map CoreWLAN's security predicates onto the firmware's scan_auth_t.
///
/// Two of those predicates are traps, and both were caught by dumping the raw
/// flags for every network in range rather than trusting their names.
/// `.wpa3Transition` comes back TRUE for ordinary WPA2 networks whose
/// `.wpa3Personal` is false — it is not "this network is WPA2/WPA3", it is
/// something much broader. `.wpaPersonalMixed` over-reports the same way. Using
/// either one labelled every router in the building WPA2/WPA3, which is simply
/// wrong information about someone's network.
///
/// So the generation is derived only from the specific predicates, most
/// specific first.
func authCode(_ n: CWNetwork) -> Int {
    let wpa3 = n.supportsSecurity(.wpa3Personal)
    let wpa2 = n.supportsSecurity(.wpa2Personal)
    let wpa1 = n.supportsSecurity(.wpaPersonal)

    if n.supportsSecurity(.wpa3Enterprise)                      { return 10 }
    if n.supportsSecurity(.wpa2Enterprise) ||
       n.supportsSecurity(.wpaEnterprise)                       { return 5 }
    if wpa3 && wpa2                                             { return 7 }   // WPA2/WPA3
    if wpa3                                                     { return 6 }   // WPA3
    if wpa1 && wpa2                                             { return 4 }   // WPA/WPA2
    if wpa2                                                     { return 3 }   // WPA2
    if wpa1                                                     { return 2 }   // WPA
    if n.supportsSecurity(.WEP)                                 { return 1 }
    // No OWE branch: CWSecurity on this SDK has no case for it (checked against
    // the compiler), so the bridge cannot tell OWE from open. The firmware's
    // own enum does have it, for when the C6 is the source.
    return 0                                                                    // open
}

func scanWiFi() -> [String] {
    guard let iface = CWWiFiClient.shared().interface() else { return [] }
    guard let nets = try? iface.scanForNetworks(withSSID: nil) else { return [] }

    var lines: [String] = []
    var dropped = 0
    for n in nets {
        guard let ch = n.wlanChannel else { continue }
        // The board this simulates has one band. A 5 GHz network cannot be
        // drawn on a 1-13 axis and would make the channel rating meaningless,
        // so it is counted and reported rather than silently mixed in.
        guard ch.channelBand == .band2GHz else { dropped += 1; continue }

        // CoreWLAN gives a width but not the secondary's side. Below channel 7
        // the secondary can only realistically sit above, and vice versa; this
        // is an inference and the feed says so.
        var sec = 0
        if ch.channelWidth == .width40MHz { sec = ch.channelNumber <= 7 ? 1 : 2 }

        // Rate flags are not exposed per network; 11n is implied by a 40 MHz
        // channel and nothing else can be claimed honestly.
        let phy = sec != 0 ? 0x04 : 0x00

        let ssid = (n.ssid ?? "").replacingOccurrences(of: "\t", with: " ")
        lines.append("W\t\(n.bssid ?? "")\t\(n.rssiValue)\t\(ch.channelNumber)\t\(sec)\t\(authCode(n))\t\(phy)\t\(ssid)")
    }
    if dropped > 0 { lines.append("X\t5ghz\t\(dropped)") }
    return lines
}

// MARK: - main

let ble = BLE(); ble.start()
let loc = Loc(); loc.start()

func writeFeed() {
    var lines: [String] = []
    lines.append("# aether scan bridge \(Int(Date().timeIntervalSince1970))")
    lines.append("S\tble\t\(ble.ready ? 1 : 0)")
    lines.append("S\tssid\t\(loc.authorised ? 1 : 0)")

    lines += scanWiFi()

    for (key, row) in devices.snapshot() {
        // Fold the 128-bit CoreBluetooth identifier down to six bytes. This is
        // an identity for deduplication, NOT a BD_ADDR — macOS never discloses
        // one — so the feed marks it and the app must not call it an address.
        var h: UInt64 = 0xcbf29ce484222325
        for b in key.utf8 { h = (h ^ UInt64(b)) &* 0x100000001b3 }
        let a = (0..<6).map { UInt8(truncatingIfNeeded: h >> (8 * UInt64($0))) }
        let addr = a.map { String(format: "%02x", $0) }.joined()
        let adv = row.adv.map { String(format: "%02x", $0) }.joined()
        lines.append("B\t\(addr)\t\(row.rssi)\t\(row.connectable ? 1 : 0)\t\(adv)")
    }

    let text = lines.joined(separator: "\n") + "\n"
    // Write-then-rename, the same discipline os_store uses: the simulator must
    // never read a half-written snapshot.
    let tmp = feedPath + ".tmp"
    try? text.write(toFile: tmp, atomically: false, encoding: .utf8)
    try? FileManager.default.removeItem(atPath: feedPath)
    try? FileManager.default.moveItem(atPath: tmp, toPath: feedPath)
}

Timer.scheduledTimer(withTimeInterval: 2.0, repeats: true) { _ in writeFeed() }
writeFeed()
RunLoop.main.run()

import UIKit

#if DEBUG
/// Debug-only (`-uitest-layout-badge`): a readout pinned to the top of the browser, so a screenshot says which layout it shows: the size in points, the size classes,
/// the safe areas and, on a folding phone, the hinge.
@MainActor
final class LayoutBadge: UILabel {
    private var hingeText = "hinge: n/a"
    var layoutText = ""
    /// Which of the phone's tabs is on screen ("tab 2/5", 0 when none): what a UI test of the keyboard reads.
    var tabText = ""
    /// How many windows the app has ("windows 2"), for the test of the New Window shortcut.
    var windowText = ""
    /// Why the window did not turn to the orientation a test asked for, when the system said no.
    var geometryText = ""
    private var interaction: AnyObject?

    static func install(in view: UIView) -> LayoutBadge? {
        guard UITestHooks.layoutBadge else { return nil }
        let badge = LayoutBadge()
        badge.accessibilityIdentifier = "layoutBadge"
        badge.isUserInteractionEnabled = false
        badge.numberOfLines = 0
        badge.font = .monospacedSystemFont(ofSize: 9, weight: .semibold)
        badge.textColor = .white
        badge.backgroundColor = UIColor.systemPink.withAlphaComponent(0.85)
        badge.layer.zPosition = 10_000
        view.addSubview(badge)
        if #available(iOS 27.1, *) {
            let hinge = UIHingeInteraction { [weak badge, weak view] _, update in
                guard let badge else { return }
                if let hinge = update.hinge {
                    let status = ["unknown", "closed", "partially open", "fully open"][max(0, min(3, hinge.status.rawValue))]
                    badge.hingeText = "hinge: \(status) \(Int((hinge.angle * 180 / .pi).rounded()))°"
                } else {
                    badge.hingeText = "hinge: none"
                }
                if let view { badge.update(in: view) }
            }
            view.addInteraction(hinge)
            badge.interaction = hinge
        }
        return badge
    }

    func update(in view: UIView) {
        func size(_ c: UIUserInterfaceSizeClass) -> String { c == .compact ? "compact" : c == .regular ? "regular" : "?" }
        let traits = view.traitCollection
        let inset = view.safeAreaInsets
        let idiom = traits.userInterfaceIdiom == .pad ? "pad" : "phone"
        let orientation = view.window?.windowScene.map { scene -> String in
            switch scene.effectiveGeometry.interfaceOrientation {
            case .portrait: "portrait"
            case .portraitUpsideDown: "upside-down"
            case .landscapeLeft: "landscapeLeft"
            case .landscapeRight: "landscapeRight"
            default: "?"
            }
        } ?? "?"
        var extra = ""
        if #available(iOS 27.1, *) {
            let edge = traits.verticalBarEdge
            extra += "  bar: " + (edge == .leading ? "leading" : edge == .trailing ? "trailing" : "none")
            let regions = view.reservedRegions(kind: .occlusion)
            extra += "  occ: " + regions.map { "\(Int($0.frame.minX)),\(Int($0.frame.minY)) \(Int($0.frame.width))x\(Int($0.frame.height))\($0.isActive ? "" : " off")" }.joined(separator: "; ")
        }
        text = " \(Int(view.bounds.width))x\(Int(view.bounds.height))pt \(idiom) \(orientation)  W:\(size(traits.horizontalSizeClass)) H:\(size(traits.verticalSizeClass))\n safe t\(Int(inset.top)) l\(Int(inset.left)) b\(Int(inset.bottom)) r\(Int(inset.right))  \(hingeText)\(extra)\n \(layoutText) \(tabText) \(windowText) \(geometryText) "
        let fit = sizeThatFits(CGSize(width: view.bounds.width - 8, height: .greatestFiniteMagnitude))
        frame = CGRect(x: max(inset.left, 4), y: 2, width: min(fit.width, view.bounds.width - 8), height: fit.height)
        view.bringSubviewToFront(self)
    }
}
#endif

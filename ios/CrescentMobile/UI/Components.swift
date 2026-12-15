import SwiftUI

/// A small tile standing in for a site icon: the first letter of the host on a
/// colour derived from it. It never makes a network request for a pin that is
/// not loaded, so a sidebar does not reveal what a person has pinned.
struct SiteTile: View {
    let url: URL?
    let title: String
    var size: CGFloat = 28

    private var letter: String {
        let host = URLResolver.displayHost(url)
        let source = host.isEmpty ? title : host
        return String(source.first(where: { $0.isLetter || $0.isNumber }) ?? "•").uppercased()
    }

    private var tint: Color {
        let host = URLResolver.displayHost(url)
        let hash = host.unicodeScalars.reduce(5381) { ($0 &* 33) &+ Int($1.value) }
        let theme = SpaceTheme.all[abs(hash) % SpaceTheme.all.count]
        return theme.colorA
    }

    var body: some View {
        Text(letter)
            .font(.system(size: size * 0.5, weight: .semibold, design: .rounded))
            .foregroundStyle(.white)
            .frame(width: size, height: size)
            .background(tint.gradient, in: RoundedRectangle(cornerRadius: size * 0.28, style: .continuous))
            .accessibilityHidden(true)
    }
}

struct SpaceBadge: View {
    let space: Space
    var size: CGFloat = 32
    var body: some View {
        let theme = SpaceTheme.theme(space.themeID)
        ZStack {
            Circle().fill(theme.gradient)
            SpaceGlyph(symbol: space.symbol, size: size * 0.45).foregroundStyle(.white)
        }
        .frame(width: size, height: size)
    }
}

/// A Space's icon. The desktop gives its Spaces (and Profiles) an emoji; Spaces made on older phone builds have an SF Symbol name. Either is
/// drawn: a name the system has a symbol for as that symbol, anything else as text.
struct SpaceGlyph: View {
    let symbol: String
    var size: CGFloat = 20

    static func isSystemSymbol(_ name: String) -> Bool {
        !name.isEmpty && name.unicodeScalars.allSatisfy { $0.isASCII } && UIImage(systemName: name) != nil
    }

    var body: some View {
        if Self.isSystemSymbol(symbol) {
            Image(systemName: symbol).font(.system(size: size, weight: .semibold))
        } else {
            Text(symbol.isEmpty ? "•" : symbol).font(.system(size: size)).lineLimit(1).minimumScaleFactor(0.5)
        }
    }
}

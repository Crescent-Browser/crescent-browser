import SwiftUI

/// Reader Mode: the article on its own, in a serif face on paper, with the text size the person picks.
struct ReaderView: View {
    let article: ReaderArticle
    let onDone: () -> Void

    @Environment(\.colorScheme) private var scheme
    @AppStorage("readerTextSize") private var size = 20.0

    var body: some View {
        NavigationStack {
            ScrollView {
                LazyVStack(alignment: .leading, spacing: size * 0.9) {
                    if !article.site.isEmpty {
                        Text(article.site.uppercased())
                            .font(.system(size: 12, weight: .semibold))
                            .tracking(1.2)
                            .foregroundStyle(Prism.accent)
                    }
                    if !article.title.isEmpty {
                        Text(article.title)
                            .font(.system(size: size * 1.6, weight: .bold, design: .serif))
                            .foregroundStyle(ink)
                            .accessibilityAddTraits(.isHeader)
                            .accessibilityIdentifier("readerTitle")
                    }
                    ForEach(article.blocks) { block in
                        view(for: block)
                    }
                }
                .textSelection(.enabled)
                .padding(.horizontal, 24)
                .padding(.vertical, 28)
                .frame(maxWidth: 720, alignment: .leading)
                .frame(maxWidth: .infinity)
            }
            .background(paper.ignoresSafeArea())
            .toolbar {
                ToolbarItem(placement: .topBarLeading) {
                    HStack(spacing: 4) {
                        Button { size = max(14, size - 2) } label: { Image(systemName: "textformat.size.smaller") }
                            .accessibilityLabel("Smaller Text")
                        Button { size = min(34, size + 2) } label: { Image(systemName: "textformat.size.larger") }
                            .accessibilityLabel("Larger Text")
                    }
                }
                ToolbarItem(placement: .topBarTrailing) {
                    Button("Done", action: onDone).fontWeight(.semibold).accessibilityIdentifier("readerDone")
                }
            }
            .toolbarBackground(paper, for: .navigationBar)
        }
        .tint(Prism.accent)
        .accessibilityIdentifier("readerView")
    }

    @ViewBuilder
    private func view(for block: ReaderArticle.Block) -> some View {
        switch block.kind {
        case .heading:
            Text(block.text).font(.system(size: size * 1.2, weight: .semibold, design: .serif)).foregroundStyle(ink)
                .padding(.top, size * 0.4)
                .accessibilityAddTraits(.isHeader)
        case .paragraph:
            Text(block.text).font(.system(size: size, design: .serif)).lineSpacing(size * 0.35).foregroundStyle(ink)
        case .item:
            HStack(alignment: .firstTextBaseline, spacing: 10) {
                Text("•").font(.system(size: size, design: .serif)).foregroundStyle(Prism.accent)
                Text(block.text).font(.system(size: size, design: .serif)).lineSpacing(size * 0.3).foregroundStyle(ink)
            }
        case .quote:
            Text(block.text).font(.system(size: size, design: .serif)).italic().lineSpacing(size * 0.35).foregroundStyle(ink.opacity(0.85))
                .padding(.leading, 16)
                .overlay(alignment: .leading) { RoundedRectangle(cornerRadius: 2).fill(Prism.accent.opacity(0.7)).frame(width: 3) }
        case .code:
            Text(block.text).font(.system(size: size * 0.8, design: .monospaced)).foregroundStyle(ink)
                .padding(12)
                .frame(maxWidth: .infinity, alignment: .leading)
                .background(ink.opacity(0.06), in: RoundedRectangle(cornerRadius: Prism.Radius.md, style: .continuous))
        }
    }

    private var paper: Color { scheme == .dark ? Prism.void1 : Prism.ink0 }
    private var ink: Color { scheme == .dark ? Prism.ink0 : Color(hex: 0x1D1B18) }
}

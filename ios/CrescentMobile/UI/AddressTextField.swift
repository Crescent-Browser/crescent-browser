import SwiftUI
import UIKit

/// The search sheet's field: a text field of UIKit's, because its long-press menu has to gain Paste and Go (as Safari's and Arc's address bars have), which
/// SwiftUI's TextField cannot do. Paste and Go replaces what is in the field with what is on the clipboard and goes to it at once.
struct AddressTextField: UIViewRepresentable {
    @Binding var text: String
    @Binding var isFocused: Bool
    /// Return, or Paste and Go: the text to go to.
    var onSubmit: (String, Bool) -> Void
    var onEdit: (_ text: String, _ marked: Bool, _ pasted: Bool) -> Void
    var onArrow: (Int) -> Void
    var onCancel: () -> Void

    func makeUIView(context: Context) -> UITextField {
        let field = FocusingTextField()
        field.delegate = context.coordinator
        field.font = UIFontMetrics(forTextStyle: .title2).scaledFont(for: .systemFont(ofSize: 22))
        field.adjustsFontForContentSizeCategory = true
        field.coordinator = context.coordinator
        field.textColor = UIColor(Prism.ink0)
        field.tintColor = Prism.accentUI
        field.attributedPlaceholder = NSAttributedString(string: "Search…", attributes: [.foregroundColor: UIColor(Prism.ink2)])
        field.autocapitalizationType = .none
        field.autocorrectionType = .no
        field.spellCheckingType = .no
        field.keyboardType = .webSearch
        field.returnKeyType = .go
        field.keyboardAppearance = .dark
        field.accessibilityIdentifier = "addressField"
        field.setContentHuggingPriority(.defaultLow, for: .horizontal)
        field.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
        field.addTarget(context.coordinator, action: #selector(Coordinator.changed(_:)), for: .editingChanged)
        return field
    }

    func updateUIView(_ field: UITextField, context: Context) {
        context.coordinator.parent = self
        if field.text != text, field.markedTextRange == nil { field.text = text }
        (field as? FocusingTextField)?.wantsFocus = isFocused
        if !isFocused, field.isFirstResponder { DispatchQueue.main.async { field.resignFirstResponder() } }
    }

    /// A text field that takes the keyboard as soon as it can: asked for before it is in a window (a sheet still rising), it waits for the window, and tries
    /// again for a moment if iOS refuses (SwiftUI's FocusState did this for the field it replaces).
    final class FocusingTextField: UITextField {
        private var pendingPaste: (id: UUID, explicit: Bool)?
        static let bulkEditLength = 12

        override func paste(_ sender: Any?) {
            markPasteLikeEdit()
            super.paste(sender)
        }

        func markPasteLikeEdit(explicit: Bool = true) {
            let edit = UUID()
            pendingPaste = (edit, explicit || pendingPaste?.explicit == true)
            // UIKit can leave the field unchanged after a paste or a proposed edit.
            // The next unrelated keystroke must not inherit that edit's provenance.
            DispatchQueue.main.async { [weak self] in
                if self?.pendingPaste?.id == edit { self?.pendingPaste = nil }
            }
        }

        func consumePaste(allowBulk: Bool = true) -> Bool {
            defer { pendingPaste = nil }
            guard let pendingPaste else { return false }
            return pendingPaste.explicit || allowBulk
        }

        weak var coordinator: Coordinator?
        override var keyCommands: [UIKeyCommand]? {
            guard markedTextRange == nil else { return super.keyCommands }
            let commands = [
                UIKeyCommand(input: UIKeyCommand.inputDownArrow, modifierFlags: [], action: #selector(down)),
                UIKeyCommand(input: UIKeyCommand.inputUpArrow, modifierFlags: [], action: #selector(up)),
                UIKeyCommand(input: UIKeyCommand.inputEscape, modifierFlags: [], action: #selector(cancel))
            ]
            commands.forEach { $0.wantsPriorityOverSystemBehavior = true }
            return commands
        }

        @objc private func down() { coordinator?.parent.onArrow(1) }
        @objc private func up() { coordinator?.parent.onArrow(-1) }
        @objc private func cancel() { coordinator?.parent.onCancel() }

        var wantsFocus = false { didSet { if wantsFocus { focusWhenReady() } } }

        override func didMoveToWindow() {
            super.didMoveToWindow()
            if window != nil { focusWhenReady() }
        }

        private func focusWhenReady(attempt: Int = 0) {
            guard wantsFocus, !isFirstResponder else { return }
            if window != nil, becomeFirstResponder() { return }
            guard attempt < 10 else { return }
            DispatchQueue.main.asyncAfter(deadline: .now() + 0.1) { [weak self] in self?.focusWhenReady(attempt: attempt + 1) }
        }
    }

    func makeCoordinator() -> Coordinator { Coordinator(self) }

    final class Coordinator: NSObject, UITextFieldDelegate {
        var parent: AddressTextField
        init(_ parent: AddressTextField) { self.parent = parent }

        func textField(_ field: UITextField, shouldChangeCharactersIn range: NSRange, replacementString replacement: String) -> Bool {
            if field.markedTextRange == nil, replacement.count >= FocusingTextField.bulkEditLength {
                (field as? FocusingTextField)?.markPasteLikeEdit(explicit: false)
            }
            return true
        }

        @objc func changed(_ field: UITextField) {
            let text = field.text ?? ""
            let marked = field.markedTextRange != nil
            let noted = (field as? FocusingTextField)?.consumePaste(allowBulk: !marked) == true
            // Some system edits report only editingChanged.
            let grewInBulk = text.count - parent.text.count >= FocusingTextField.bulkEditLength
            parent.text = text
            parent.onEdit(text, marked, noted || (!marked && grewInBulk))
        }
        func textFieldDidBeginEditing(_ textField: UITextField) { parent.isFocused = true }
        func textFieldDidEndEditing(_ textField: UITextField) { parent.isFocused = false }

        func textFieldShouldReturn(_ textField: UITextField) -> Bool {
            guard textField.markedTextRange == nil else { return true }
            parent.onSubmit(textField.text ?? "", false)
            return false
        }

        /// The menu a long press shows: Paste and Go first, when the clipboard holds something (asked without reading it, so iOS's "Allow Paste" only comes
        /// with the choice), then what iOS offers (Paste, AutoFill…).
        func textField(_ textField: UITextField, editMenuForCharactersIn range: NSRange, suggestedActions: [UIMenuElement]) -> UIMenu? {
            let board = UIPasteboard.general
            guard board.hasStrings || board.hasURLs else { return nil }
            let go = UIAction(title: "Paste and Go", image: UIImage(systemName: "doc.on.clipboard"), identifier: UIAction.Identifier("pasteAndGo")) { [weak self, weak textField] _ in
                guard let self, let textField else { return }
                // one read of the clipboard (the address if it holds one, else the text): iOS asks once for what another app copied
                let board = UIPasteboard.general
                let pasted = (board.hasURLs ? board.url?.absoluteString : board.string)?.trimmingCharacters(in: .whitespacesAndNewlines) ?? ""
                guard !pasted.isEmpty else { return }
                textField.text = pasted              // what is in the field is replaced
                self.parent.text = pasted
                self.parent.onEdit(pasted, false, true)
                self.parent.onSubmit(pasted, true)
            }
            return UIMenu(children: [go] + suggestedActions)
        }
    }
}

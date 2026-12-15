// Copyright 2026 Crescent Authors. MIT License.
import Foundation

/// Logical page coordinates increase in the same order as the Space buttons, in either layout direction.
enum SpacePager {
    static func direction(rightToLeft: Bool) -> CGFloat { rightToLeft ? -1 : 1 }

    static func position(translation: CGFloat, width: CGFloat, index: Int, count: Int, rightToLeft: Bool) -> CGFloat {
        guard width > 0, count > 1 else { return 0 }
        let travel = -translation * direction(rightToLeft: rightToLeft) / width
        if (travel < 0 && index == 0) || (travel > 0 && index == count - 1) {
            return 0.28 * travel / (1 + abs(travel))
        }
        return min(1, max(-1, travel))
    }

    static func target(translation: CGFloat, velocity: CGFloat, width: CGFloat, index: Int, count: Int,
                       rightToLeft: Bool) -> Int {
        guard width > 0, count > 1 else { return index }
        let sign = direction(rightToLeft: rightToLeft)
        let travel = -translation * sign
        let speed = -velocity * sign
        let flick = abs(travel) >= 16 && abs(speed) >= 450 && travel * speed > 0
        let projected = flick ? travel + speed * 0.25 : travel
        guard abs(projected) >= width / 3 else { return index }
        return min(count - 1, max(0, index + (projected > 0 ? 1 : -1)))
    }

    static func progress(of index: Int, at position: CGFloat) -> CGFloat {
        max(0, 1 - abs(CGFloat(index) - position))
    }
}

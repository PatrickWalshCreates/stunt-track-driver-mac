// SPDX-License-Identifier: GPL-3.0-or-later
// The launcher's own artwork, drawn in code. No picture from the games ships with it: the posters
// come from the player's own discs once they are chosen.
import AppKit
import SwiftUI

enum Palette {
    static let night = Color(red: 0.03, green: 0.05, blue: 0.13)
    static let blue = Color(red: 0.07, green: 0.20, blue: 0.55)
    static let orange = Color(red: 1.0, green: 0.46, blue: 0.05)
    static let ember = Color(red: 0.72, green: 0.20, blue: 0.02)
    static let yellow = Color(red: 1.0, green: 0.82, blue: 0.16)
    static let dirt = Color(red: 0.42, green: 0.22, blue: 0.09)
}

/// Dark blue checks in a spotlight.
struct Checks: View {
    var body: some View {
        Canvas { context, size in
            let box = CGRect(origin: .zero, size: size), cell = max(size.width, size.height) / 16
            context.fill(Path(box), with: .color(Palette.night))
            for y in 0...Int(size.height / cell) + 2 {
                for x in 0...Int(size.width / cell) + 4 where (x + y) % 2 == 0 {
                    let slant = CGFloat(y) * cell * 0.25
                    context.fill(Path(CGRect(x: CGFloat(x) * cell - slant, y: CGFloat(y) * cell, width: cell, height: cell)), with: .color(Palette.blue.opacity(0.32)))
                }
            }
            context.fill(Path(box), with: .radialGradient(Gradient(colors: [Palette.blue.opacity(0.75), .clear, .black.opacity(0.55)]),
                center: CGPoint(x: size.width * 0.52, y: size.height * 0.42), startRadius: 0, endRadius: max(size.width, size.height) * 0.72))
        }
    }
}

/// A strip of toy track that runs in, loops once and leaves; `dirt` makes it a mound with a jump.
struct Track: View {
    var dirt = false
    var body: some View {
        Canvas { context, size in
            let w = size.width, h = size.height, wide = min(w, h) * 0.13
            func strip(_ path: Path) {
                context.drawLayer { layer in
                    layer.addFilter(.shadow(color: .black.opacity(0.6), radius: wide * 0.3, y: wide * 0.2))
                    layer.stroke(path, with: .color(Palette.ember), style: StrokeStyle(lineWidth: wide, lineCap: .butt, lineJoin: .round))
                }
                context.stroke(path, with: .linearGradient(Gradient(colors: [Palette.yellow, Palette.orange, Palette.ember]), startPoint: .zero, endPoint: CGPoint(x: w * 0.4, y: h)),
                               style: StrokeStyle(lineWidth: wide * 0.78, lineJoin: .round))
                context.stroke(path, with: .color(Palette.ember.opacity(0.55)), style: StrokeStyle(lineWidth: wide * 0.10, lineJoin: .round))
            }
            if dirt {
                let mound = Path { p in
                    p.move(to: CGPoint(x: -10, y: h)); p.addLine(to: CGPoint(x: -10, y: h * 0.80))
                    p.addCurve(to: CGPoint(x: w * 0.46, y: h * 0.56), control1: CGPoint(x: w * 0.2, y: h * 0.82), control2: CGPoint(x: w * 0.32, y: h * 0.58))
                    p.addCurve(to: CGPoint(x: w + 10, y: h * 0.86), control1: CGPoint(x: w * 0.56, y: h * 0.96), control2: CGPoint(x: w * 0.72, y: h * 0.84))
                    p.addLine(to: CGPoint(x: w + 10, y: h)); p.closeSubpath()
                }
                context.fill(mound, with: .linearGradient(Gradient(colors: [Color(red: 0.68, green: 0.38, blue: 0.15), Palette.dirt, .black]), startPoint: CGPoint(x: 0, y: h * 0.5), endPoint: CGPoint(x: 0, y: h * 1.1)))
                for i in 0..<70 {      // clods in the air
                    let a = CGFloat((i * 73) % 97) / 97, b = CGFloat((i * 41) % 89) / 89, s = w * (0.004 + 0.012 * CGFloat((i * 29) % 31) / 31)
                    context.fill(Path(ellipseIn: CGRect(x: w * (0.06 + 0.44 * a), y: h * (0.70 - 0.45 * b * (0.3 + a)), width: s, height: s * 0.8)), with: .color(Palette.dirt.opacity(0.95)))
                }
            } else {
                let r = min(w, h) * 0.31, middle = CGPoint(x: w * 0.56, y: h * 0.46)
                strip(Path { p in
                    p.move(to: CGPoint(x: w * 1.05, y: h * 0.60)); p.addQuadCurve(to: CGPoint(x: middle.x, y: middle.y + r), control: CGPoint(x: w * 0.8, y: h * 0.76))
                })
                strip(Path { p in p.addEllipse(in: CGRect(x: middle.x - r, y: middle.y - r, width: 2 * r, height: 2 * r)) })
                strip(Path { p in
                    p.move(to: CGPoint(x: -w * 0.05, y: h * 0.90)); p.addQuadCurve(to: CGPoint(x: middle.x + r * 0.3, y: middle.y + r * 0.955), control: CGPoint(x: w * 0.3, y: h * 0.88))
                })
            }
        }
    }
}

/// A little die-cast car seen from the side; `buggy` gives it a cage and big wheels.
struct Car: View {
    var buggy = false
    var body: some View {
        Canvas { context, size in
            let w = size.width
            func at(_ x: CGFloat, _ y: CGFloat) -> CGPoint { CGPoint(x: x * w, y: y * w) }
            let paint = buggy ? [Color(red: 0.86, green: 0.95, blue: 0.25), Color(red: 0.40, green: 0.52, blue: 0.05)] : [Color(red: 0.30, green: 0.62, blue: 1), Color(red: 0.02, green: 0.10, blue: 0.48)]
            let shade = GraphicsContext.Shading.linearGradient(Gradient(colors: paint), startPoint: at(0, 0.08), endPoint: at(0, 0.36))
            if buggy {
                let cage = Path { p in
                    p.move(to: at(0.16, 0.24)); p.addLine(to: at(0.30, 0.04)); p.addLine(to: at(0.56, 0.04)); p.addLine(to: at(0.76, 0.24))
                    p.move(to: at(0.30, 0.04)); p.addLine(to: at(0.42, 0.24)); p.move(to: at(0.56, 0.04)); p.addLine(to: at(0.42, 0.24))
                }
                context.stroke(cage, with: shade, style: StrokeStyle(lineWidth: w * 0.03, lineCap: .round, lineJoin: .round))
                context.fill(Path { p in
                    p.move(to: at(0.06, 0.22)); p.addLine(to: at(0.74, 0.20)); p.addLine(to: at(0.97, 0.27)); p.addLine(to: at(0.94, 0.33)); p.addLine(to: at(0.10, 0.33)); p.closeSubpath()
                }, with: shade)
            } else {
                context.fill(Path { p in
                    p.move(to: at(0.03, 0.16)); p.addQuadCurve(to: at(0.30, 0.13), control: at(0.16, 0.14))
                    p.addCurve(to: at(0.62, 0.14), control1: at(0.38, 0.03), control2: at(0.50, 0.03))
                    p.addQuadCurve(to: at(0.98, 0.27), control: at(0.90, 0.16)); p.addLine(to: at(0.96, 0.32)); p.addLine(to: at(0.05, 0.32)); p.closeSubpath()
                }, with: shade)
                context.fill(Path { p in
                    p.move(to: at(0.34, 0.135)); p.addCurve(to: at(0.58, 0.14), control1: at(0.40, 0.055), control2: at(0.49, 0.055)); p.closeSubpath()
                }, with: .color(Color(red: 0.03, green: 0.05, blue: 0.12)))
                context.stroke(Path { p in p.move(to: at(0.06, 0.225)); p.addQuadCurve(to: at(0.92, 0.245), control: at(0.5, 0.20)) }, with: .color(.white.opacity(0.75)), lineWidth: w * 0.012)
            }
            let r = buggy ? 0.115 : 0.078
            for x in [CGFloat(0.21), 0.78] {
                func ring(_ k: CGFloat, _ color: Color) { context.fill(Path(ellipseIn: CGRect(x: (x - r * k) * w, y: (0.32 - r * k) * w, width: 2 * r * k * w, height: 2 * r * k * w)), with: .color(color)) }
                ring(1, Color(white: 0.06)); ring(0.62, Color(white: 0.85)); ring(0.46, Color(white: 0.35)); ring(0.2, Palette.yellow)
            }
        }.aspectRatio(1 / 0.45, contentMode: .fit)
    }
}

/// What stands in a game's place until its disc is chosen.
struct Poster: View {
    let title: Title
    var body: some View {
        GeometryReader { g in
            let w = g.size.width, h = g.size.height, second = title.id == "std2"
            ZStack(alignment: .topLeading) {
                Checks(); Track(dirt: second)
                Car(buggy: second).frame(width: w * 0.40).rotationEffect(.degrees(second ? -20 : 2))
                    .shadow(color: .black.opacity(0.55), radius: 7, y: 6).offset(x: second ? w * 0.47 : w * 0.08, y: second ? h * 0.27 : h * 0.62)
                VStack(alignment: .leading, spacing: -6) {
                    Lettering(text: "STUNT TRACK", size: w * 0.088)
                    Lettering(text: second ? "DRIVER 2" : "DRIVER", size: w * 0.088)
                }.padding(w * 0.045)
            }
        }.clipped()
    }
}

struct Lettering: View {
    let text: String, size: CGFloat
    var body: some View {
        Text(text).font(.system(size: size, weight: .black)).italic().fontWidth(.expanded).fixedSize()
            .foregroundStyle(LinearGradient(colors: [.white, Palette.yellow, Palette.orange], startPoint: .top, endPoint: .bottom))
            .shadow(color: .black.opacity(0.9), radius: 1, x: 2, y: 2).shadow(color: .black.opacity(0.5), radius: 6)
    }
}

struct AppMark: View {
    var body: some View {
        GeometryReader { g in
            let s = g.size.width
            ZStack {
                Checks(); Track()
                Car().frame(width: s * 0.56).rotationEffect(.degrees(-5)).shadow(color: .black.opacity(0.6), radius: s * 0.02, y: s * 0.02).offset(x: -s * 0.08, y: s * 0.22)
            }.frame(width: s, height: s).clipShape(RoundedRectangle(cornerRadius: s * 0.225, style: .continuous))
        }
    }
}

/// Square pieces of the player's own title pictures, for the finished games' icons.
enum Cutout {
    static func car(_ image: NSImage, _ id: String) -> NSImage? {
        guard let whole = image.cgImage(forProposedRect: nil, context: nil, hints: nil) else { return nil }
        let box = id == "std1" ? CGRect(x: 90, y: 118, width: 320, height: 320) : CGRect(x: 188, y: 80, width: 230, height: 230)
        return whole.cropping(to: box).map { NSImage(cgImage: $0, size: box.size) }
    }
}

struct GameIcon: View {
    let picture: NSImage
    var body: some View {
        GeometryReader { g in
            Image(nsImage: picture).resizable().interpolation(.high).clipShape(RoundedRectangle(cornerRadius: g.size.width * 0.225, style: .continuous))
        }
    }
}

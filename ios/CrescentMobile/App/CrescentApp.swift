import TipKit
import UIKit

@main
final class AppDelegate: UIResponder, UIApplicationDelegate {
    func application(_ application: UIApplication,
                     didFinishLaunchingWithOptions launchOptions: [UIApplication.LaunchOptionsKey: Any]? = nil) -> Bool {
        BackgroundSync.register {
            let report = await AppEnvironment.shared.deliver(reason: .backgroundRefresh)
            return report?.finishedCleanly ?? true
        }
        Task { await AppEnvironment.shared.start() }
        configureTips()
        return true
    }

    func application(_ application: UIApplication, configurationForConnecting connectingSceneSession: UISceneSession,
                     options: UIScene.ConnectionOptions) -> UISceneConfiguration {
        let config = UISceneConfiguration(name: "Default", sessionRole: connectingSceneSession.role)
        config.delegateClass = SceneDelegate.self
        return config
    }

    /// TipKit, for the one tip the app has (`SpacesHoldTip`). Its store is on the phone.
    @MainActor private func configureTips() {
        let nudge = SpacesHoldNudge()
        #if DEBUG
        if UITestHooks.reset {
            try? Tips.resetDatastore()
            nudge.reset()
        }
        if UITestHooks.spacesTipDue { nudge.noteLongWay(); nudge.noteLongWay() }
        #endif
        nudge.noteLaunch()
        try? Tips.configure([.displayFrequency(.immediate), .datastoreLocation(.applicationDefault)])
        SpacesHoldTip.isDue = nudge.isDue
    }

    func applicationDidReceiveMemoryWarning(_ application: UIApplication) {
        AppEnvironment.shared.engine.evictHidden()
    }
}

final class SceneDelegate: UIResponder, UIWindowSceneDelegate {
    var window: UIWindow?
    private var controller: BrowserViewController?
    /// Locked Private Browsing's cover over this window.
    private var shield: PrivateShield?

    func scene(_ scene: UIScene, willConnectTo session: UISceneSession, options connectionOptions: UIScene.ConnectionOptions) {
        guard let windowScene = scene as? UIWindowScene else { return }
        let env = AppEnvironment.shared
        env.phoneWasUnlocked()          // (a window is built on the person's model, if the app could not read it when it started and can now)
        let restoration = session.stateRestorationActivity ?? connectionOptions.userActivities.first
        // A new window with nothing to restore opens on a fresh tab, as on the desktop;
        // it must not take the page another window is showing.
        let state = WindowState.restored(from: restoration, store: env.store, startFresh: restoration == nil && env.hasWindows)
        let controller = BrowserViewController(environment: env, state: state)
        self.controller = controller
        let window = UIWindow(windowScene: windowScene)
        window.rootViewController = controller
        window.makeKeyAndVisible()
        self.window = window
        shield = PrivateShield(scene: windowScene, main: window, lock: env.privateLock, state: state) { [weak controller] in controller?.leavePrivateBrowsing() }
        if let url = connectionOptions.urlContexts.first?.url { controller.openExternalURL(url) }
    }

    func scene(_ scene: UIScene, openURLContexts URLContexts: Set<UIOpenURLContext>) {
        if let url = URLContexts.first?.url { controller?.openExternalURL(url) }
    }

    func sceneDidDisconnect(_ scene: UIScene) {
        // a window closed while it showed private tabs: leaving private browsing, for the lock
        if let controller, controller.state.isPrivate { AppEnvironment.shared.windowLeftPrivate(controller) }
    }

    func sceneDidBecomeActive(_ scene: UIScene) {
        shield?.didBecomeActive()
        AppEnvironment.shared.prepareAddressIndexes()
        Task { await AppEnvironment.shared.deliver(reason: .foreground) }
    }

    func sceneWillResignActive(_ scene: UIScene) {
        if shield?.willResignActive(privateDraft: controller?.hasPrivateAddressDraft == true) == true {
            controller?.discardPrivateAddressDraft()
        }
        controller?.captureVisibleTab()
        AppEnvironment.shared.persistNow()
    }

    func sceneDidEnterBackground(_ scene: UIScene) {
        // Locked Private Browsing locks when no window of the app is in front any more (another window may still be), and so when the phone locks.
        if !UIApplication.shared.connectedScenes.contains(where: { $0.activationState == .foregroundActive || $0.activationState == .foregroundInactive }) {
            AppEnvironment.shared.privateLock.appLeft()
        }
        shield?.didEnterBackground()
        // Looks for the computer only while the app is open (another window may still be in front).
        if UIApplication.shared.applicationState != .active { AppEnvironment.shared.accountLink.stop(); AppEnvironment.shared.sync.stopWatchingForHub(); AppEnvironment.shared.sync.stopWatchingForChanges() }
        AppEnvironment.shared.persistNow()
        BackgroundSync.schedule()
    }

    func stateRestorationActivity(for scene: UIScene) -> NSUserActivity? {
        controller?.state.activity()
    }
}

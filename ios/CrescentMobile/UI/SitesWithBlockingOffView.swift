import SwiftUI

/// Settings › Global Site Settings › Sites With Blocking Off: the sites a person turned blocking off for from the page sheet, a section for each Profile when there is more than
/// one. Swipe (or Edit) to take one off the list; blocking is back for that site, in that Profile's open tabs at once and on the next load.
struct SitesWithBlockingOffView: View {
    let environment: AppEnvironment

    private var siteBlocking: SiteBlocking { environment.siteBlocking }

    /// The Profiles that have sites, in the order the phone lists its Profiles.
    private var sections: [(profile: Profile, hosts: [String])] {
        environment.store.profiles.compactMap { profile in
            guard let hosts = siteBlocking.sites[profile.id], !hosts.isEmpty else { return nil }
            return (profile, hosts)
        }
    }

    var body: some View {
        let sections = self.sections
        List {
            if sections.isEmpty {
                ContentUnavailableView("No Sites", systemImage: "shield", description: Text("Sites where you turn blocking off appear here."))
                    .listRowBackground(Color.clear)
                    .accessibilityIdentifier("blockingOffEmpty")
            } else {
                ForEach(sections, id: \.profile.id) { section in
                    Section {
                        ForEach(section.hosts, id: \.self) { host in
                            Text(host)
                                .accessibilityIdentifier("blockingOffSite-\(host)")
                                .swipeActions(edge: .trailing, allowsFullSwipe: true) {
                                    Button(role: .destructive) { remove(host, in: section.profile) } label: { Label("Remove", systemImage: "trash") }
                                        .accessibilityIdentifier("blockingOffRemove")
                                }
                        }
                        .onDelete { offsets in for index in offsets { remove(section.hosts[index], in: section.profile) } }
                    } header: {
                        if environment.store.profiles.count > 1 { Text(section.profile.name) }
                    }
                }
                Section {} footer: {
                    Text("On these sites, ads, trackers and cookie banners are not blocked. They are still blocked when these sites appear inside other pages.")
                }
            }
        }
        .navigationTitle("Sites With Blocking Off")
        .navigationBarTitleDisplayMode(.inline)
        .toolbar { if !sections.isEmpty { ToolbarItem(placement: .topBarTrailing) { EditButton() } } }
    }

    private func remove(_ host: String, in profile: Profile) {
        siteBlocking.remove(host: host, profile: profile.id)
        environment.engine.reapplySiteBlocking(host: host, profileID: profile.id)
    }
}

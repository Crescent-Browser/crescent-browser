// Copyright 2026 Crescent Authors. MIT License.
// A phone's changes, made in the browser: the actions of an apply plan (native/core/sync/apply.h) carried out on the Profiles' Spaces, folders and pins, the way the browser's own
// commands make them (crescent/window_pins.h keeps every window's copy of a pin in step; the Space and folder records are each Profile's prefs). UI thread only. Compiled with the
// browser view.
#ifndef CRESCENT_PHONE_SYNC_APPLY_H_
#define CRESCENT_PHONE_SYNC_APPLY_H_

#include "crescent/removal_markers.h"
#include <set>
#include <string>
#include <vector>

#include <native/core/sync/apply.h>

#include "base/values.h"

#include "crescent/mass_removal_policy.h"
#include "crescent/phone_sync_collect.h"

namespace crescent::phone_sync {

// Makes the plan's actions, in order, in the Profiles with a normal window open that `snapshot` covers (RunApplyActions: an action in any other Profile is refused, and with no Profile
// covered nothing runs); `done[i]` says whether action i was made (one that was not is planned again next time: see RecordAfterApply). `ids` maps the Hub's ids to the browser's, and gets
// the ids of what is made (a phone's id becomes the browser's own, kept in `ids`). `excluded_folders` (every caller passes one, nullptr for none): the folders that hold a Hub Profile's id and are
// neither linked nor Hub-owned (mac_sync_policy.h: the invariant) are not in the map from Hub Profile ids to Profiles, so nothing is applied to them. `*refused` counts the actions that were refused.
// `archived` gets, for each Space removed, the Space whose Archive has its pages.
// `why`, with no default: kApplied for the apply round (what another computer removed goes with no marker), kPersonDeleted for the QA edits that stand for the person's own deletion.
std::vector<bool> ApplyToBrowser(const crescent::sync::ApplyPlan& plan, const crescent::sync::PublishSnapshot& snapshot, NodeIds* ids,
                                 const std::set<std::string>* excluded_folders, size_t* refused, crescent::mass_removal::ArchivedSpaces* archived, size_t limit, removals::Why why);

// One change as a test run writes it in its edits file (phone_sync_qa.h): {"op":"create"|"rename"|"remove"|"move"|"order","type","id","parent","name"|"url","title","profile","order":[ids]}.
crescent::sync::ApplyAction QaEditAction(const base::DictValue& edit);
// A test's {"op":"move-space","id":<a Space>,"profile":<its Profile>,"to":<another Profile>}, ids as the Hub has them: the Space goes to the other Profile of this computer as from its menu.
// `folders`: the folder of each Profile by its Hub id. False when there is no such Space or no window of its Profile.
bool QaMoveSpace(const base::DictValue& edit, const NodeIds& ids, const std::map<std::string, std::string>& folders);

}  // namespace crescent::phone_sync

#endif  // CRESCENT_PHONE_SYNC_APPLY_H_

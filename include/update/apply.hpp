#pragma once

// System updates applied at boot (src/update/apply.cpp, plans/update-service.md).
namespace SystemUpdate {

// On a writable root: finishes /config/update/apply (the update someone chose
// to install at the restart) or /config/update/rollback (go back to the
// version kept in /config/update/previous), under the "Installing update"
// screen. Called once the root is mounted, before anything runs from it.
void applyPending();

// Puts the previous version's files back. False when none is kept.
bool rollback();

}

// MPC Track Mixer - settings window and the per-track volume popup.
// Copyright (c) 2026 MPC Track Mixer contributors. MIT License.
#pragma once

namespace Ui {
void FilterCreated();   // starts the UI thread once per process
void SessionChanged();  // the active file or its settings changed
void OpenSettings();
}

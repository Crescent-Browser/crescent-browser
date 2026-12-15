// Copyright 2026 Crescent Authors. MIT License.
// Reading a small file that may be anything: the config folder's files and the shipped themes (config_service.cc, theme_files.cc).
#ifndef CRESCENT_READ_REGULAR_FILE_H_
#define CRESCENT_READ_REGULAR_FILE_H_

#include <cstddef>
#include <string>

#include "base/files/file_path.h"

namespace crescent {

enum class ReadOutcome { kOk, kAbsent, kNotRegular, kTooLarge, kFailed };

// Reads a regular file of at most `max_bytes`. On POSIX the file is opened without blocking and checked with fstat on the open descriptor, so a pipe that
// took the file's place a moment ago is told apart without ever waiting for a writer. May block: not for the UI thread outside startup.
ReadOutcome ReadRegularFile(const base::FilePath& path, size_t max_bytes, std::string* out);

// The same for a file Crescent writes for itself, which has to be a plain file of its own: a link is not followed and a file with a second name is kNotRegular.
// It is opened once, and its type, link count and size are those of what is then read.
ReadOutcome ReadOwnRegularFile(const base::FilePath& path, size_t max_bytes, std::string* out);

}  // namespace crescent

#endif  // CRESCENT_READ_REGULAR_FILE_H_

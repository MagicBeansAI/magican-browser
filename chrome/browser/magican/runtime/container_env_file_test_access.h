// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_MAGICAN_RUNTIME_CONTAINER_ENV_FILE_TEST_ACCESS_H_
#define CHROME_BROWSER_MAGICAN_RUNTIME_CONTAINER_ENV_FILE_TEST_ACCESS_H_

#include <memory>
#include <string>
#include <string_view>
#include <utility>

#include "base/files/file_path.h"
#include "base/files/scoped_file.h"
#include "base/functional/callback.h"
#include "base/functional/function_ref.h"
#include "base/types/expected.h"
#include "chrome/browser/magican/runtime/container_env_file.h"

namespace magican::runtime {

// The unit tests' way into ContainerEnvFile's create (self x3 r1 m2). This
// header is a source of the testonly :unit_tests target only, so no
// production target can include it.
class ContainerEnvFileTestAccess {
 public:
  // ContainerEnvFile::Create with a fixed directory name and `write` in
  // place of the write and fsync of `contents` to the new file's fd, so a
  // test can fail them (and make the cleanup's unlink fail too).
  static base::expected<std::unique_ptr<ContainerEnvFile>, std::string>
  CreateWithWriter(base::ScopedFD run_dir,
                   const base::FilePath& run_dir_path,
                   const std::string& dir_name,
                   std::string_view contents,
                   base::OnceClosure on_removal_failure,
                   base::FunctionRef<bool(int, std::string_view)> write) {
    return ContainerEnvFile::CreateNamed(std::move(run_dir), run_dir_path,
                                         dir_name, contents,
                                         std::move(on_removal_failure), write);
  }
};

}  // namespace magican::runtime

#endif  // CHROME_BROWSER_MAGICAN_RUNTIME_CONTAINER_ENV_FILE_TEST_ACCESS_H_

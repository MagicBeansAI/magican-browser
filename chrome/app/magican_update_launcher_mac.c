// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

// The two Magican browser executables load versioned libraries explicitly.
// A direct Mach-O dependency would let dyld resolve those libraries before
// the launcher can synchronize with a bundle exchange.

#include <dlfcn.h>
#include <fcntl.h>
#include <libproc.h>
#include <limits.h>
#include <mach-o/dyld.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "base/compiler_specific.h"
#include "chrome/common/chrome_version.h"
#include "chrome/common/magican_update_launch_lock.h"

static const char kRelaunchGuard[] = "MAGICAN_UPDATE_LAUNCH_RETRIED";
static const char kFrameworkDir[] =
    "Contents/Frameworks/" PRODUCT_FULLNAME_STRING
    " Framework.framework/Versions/" CHROME_VERSION_STRING;

__attribute__((noreturn)) static void FailLaunch(const char* reason) {
  fprintf(stderr, "Magican launcher: %s\n", reason);
  exit(EXIT_FAILURE);
}

static void StripComponents(char* path, int count) {
  while (count-- > 0) {
    char* slash = strrchr(path, '/');
    if (!slash) {
      FailLaunch("Invalid app bundle path");
    }
    *slash = '\0';
  }
}

static void RestorePublicBundlePath(char* bundle,
                                    char* executable,
                                    size_t executable_size) {
  static const char kStage[] = ".app.update";
  static const char kBackup[] = ".app.previous";
  const size_t length = strlen(bundle);
  const char* suffix = NULL;
  if (length >= sizeof(kStage) - 1 &&
      strcmp(bundle + length - (sizeof(kStage) - 1), kStage) == 0) {
    suffix = kStage;
  } else if (length >= sizeof(kBackup) - 1 &&
             strcmp(bundle + length - (sizeof(kBackup) - 1), kBackup) == 0) {
    suffix = kBackup;
  }
  if (!suffix) {
    return;
  }
  char path[PATH_MAX];
  const size_t public_length = length - strlen(suffix) + strlen(".app");
  const int size = snprintf(path, sizeof(path), "%.*s%s", (int)public_length,
                            bundle, executable + length);
  if (size < 0 || (size_t)size >= sizeof(path) ||
      (size_t)size >= executable_size) {
    FailLaunch("The installed launcher path is too long");
  }
  UNSAFE_TODO(memcpy(executable, path, size + 1));
  UNSAFE_TODO(bundle[public_length] = '\0');
}

static int LockBundleParent(const char* parent,
                            const char* launch_path,
                            char* argv[]) {
  int fd = open(*parent ? parent : "/", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (fd < 0) {
    FailLaunch("Could not open the app's parent directory");
  }
  if (MagicanUpdateFlock(fd, LOCK_SH) != 0) {
    int error = errno;
    close(fd);
    // A volume without advisory locking can still run the browser. The
    // updater requires a matching descriptor and offers a manual install.
    if (error == ENOTSUP || error == EOPNOTSUPP || error == ENOSYS ||
        error == EINVAL || error == EBADF || error == EROFS) {
      return -1;
    }
    FailLaunch("Could not coordinate with the app updater");
  }

  // The kernel may have entered the old launcher just before the exchange.
  // If its executable vnode moved while we waited, exec the installed
  // pathname before loading any version-specific code.
  char loaded_path[PROC_PIDPATHINFO_MAXSIZE];
  char canonical[PATH_MAX];
  if (proc_pidpath(getpid(), loaded_path, sizeof(loaded_path)) <= 0 ||
      !realpath(loaded_path, canonical) ||
      strcmp(canonical, launch_path) != 0) {
    if (getenv(kRelaunchGuard) || setenv(kRelaunchGuard, "1", 1) != 0) {
      FailLaunch("The running launcher does not match the installed app");
    }
    execv(launch_path, argv);
    FailLaunch("Could not reopen the installed app after the update");
  }
  unsetenv(kRelaunchGuard);
  return fd;
}

static void* LoadAppLibrary(const char* bundle, const char* relative) {
  char path[PATH_MAX];
  int size =
      snprintf(path, sizeof(path), "%s/%s/%s", bundle, kFrameworkDir, relative);
  if (size < 0 || (size_t)size >= sizeof(path)) {
    FailLaunch("The versioned framework path is too long");
  }
  void* handle = dlopen(path, RTLD_LAZY | RTLD_LOCAL | RTLD_FIRST);
  if (!handle) {
    FailLaunch(dlerror());
  }
  return handle;
}

__attribute__((visibility("default"))) int main(int argc, char* argv[]) {
  char executable[PATH_MAX];
  uint32_t length = sizeof(executable);
  char canonical[PATH_MAX];
  if (_NSGetExecutablePath(executable, &length) != 0 ||
      !realpath(executable, canonical)) {
    FailLaunch("Could not resolve the app launcher");
  }
  char bundle[PATH_MAX];
  UNSAFE_TODO(memcpy(bundle, canonical, strlen(canonical) + 1));
#if defined(MAGICAN_FENCED_LAUNCHER)
  // Outer.app/Contents/Helpers/Fenced.app/Contents/MacOS/executable.
  StripComponents(bundle, 6);
#else
  StripComponents(bundle, 3);
#endif
  RestorePublicBundlePath(bundle, canonical, sizeof(canonical));
  char parent[PATH_MAX];
  UNSAFE_TODO(memcpy(parent, bundle, strlen(bundle) + 1));
  StripComponents(parent, 1);
  int launch_fd = LockBundleParent(parent, canonical, argv);

  // Preserve Apéritif's early allocator and sandbox initialization and its
  // ordering before the browser framework.
  void* aperitif = LoadAppLibrary(bundle, "Libraries/libaperitif.dylib");
  void (*check_initialized)(void) =
      (void (*)(void))dlsym(aperitif, "AperitifCheckInitialized");
  if (!check_initialized) {
    FailLaunch(dlerror());
  }
  check_initialized();
  unsetenv(MAGICAN_UPDATE_LAUNCH_LOCK_FD);
  if (launch_fd >= 0) {
    char descriptor[32];
    snprintf(descriptor, sizeof(descriptor), "%d", launch_fd);
    if (setenv(MAGICAN_UPDATE_LAUNCH_LOCK_FD, descriptor, 1) != 0) {
      FailLaunch("Could not retain the app update launch lock");
    }
  }
  void* framework =
      LoadAppLibrary(bundle, PRODUCT_FULLNAME_STRING " Framework");
  int (*chrome_main)(int, char**) =
      (int (*)(int, char**))dlsym(framework, "ChromeMain");
  if (!chrome_main) {
    FailLaunch(dlerror());
  }
  exit(chrome_main(argc, argv));
}

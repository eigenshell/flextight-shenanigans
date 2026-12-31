/* SPDX-License-Identifier: GPL-2.0-or-later */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "file_write_windows.h"

#include <sddl.h>
#include <stdbool.h>
#include <stdio.h>

#define TEMP_PATH_BYTES 420
#define TEMP_SUFFIX ".tmp"
#define ONLY_THIS_USER_AND_SYSTEM "D:P(A;;FA;;;%s)(A;;FA;;;SY)"
#define SDDL_BYTES 256

static int32_t file_write_windows_replace(const char* from_path,
                                          const char* to_path) {
  return MoveFileExA(from_path, to_path,
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0
           ? 0
           : -1;
}

static PSECURITY_DESCRIPTOR new_descriptor_for_this_user_and_system(void) {
  HANDLE token;
  union {
    TOKEN_USER user;
    BYTE bytes[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
  } who;
  DWORD length = 0;
  char* sid = NULL;
  char sddl[SDDL_BYTES];
  PSECURITY_DESCRIPTOR descriptor = NULL;
  if(OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token) == 0)
    return NULL;
  BOOL is_known =
    GetTokenInformation(token, TokenUser, &who, sizeof who, &length);
  CloseHandle(token);
  if(is_known == 0 || ConvertSidToStringSidA(who.user.User.Sid, &sid) == 0)
    return NULL;
  int written = snprintf(sddl, sizeof sddl, ONLY_THIS_USER_AND_SYSTEM, sid);
  LocalFree(sid);
  if(written < 0 ||
     (size_t)written >= sizeof sddl ||
     ConvertStringSecurityDescriptorToSecurityDescriptorA(
       sddl, SDDL_REVISION_1, &descriptor, NULL) == 0)
    return NULL;
  return descriptor;
}

static HANDLE create_for_this_user_alone(const char* path) {
  PSECURITY_DESCRIPTOR descriptor = new_descriptor_for_this_user_and_system();
  if(descriptor == NULL) return INVALID_HANDLE_VALUE;
  SECURITY_ATTRIBUTES attributes = {sizeof attributes, descriptor, FALSE};
  DeleteFileA(path);
  HANDLE file = CreateFileA(path, GENERIC_WRITE, 0, &attributes, CREATE_NEW,
                            FILE_ATTRIBUTE_NORMAL, NULL);
  LocalFree(descriptor);
  return file;
}

int32_t file_write_windows_whole_and_sync(const char* path, const char* bytes,
                                          size_t length_bytes) {
  char temp_path[TEMP_PATH_BYTES];
  int written = snprintf(temp_path, sizeof temp_path, "%s" TEMP_SUFFIX, path);
  if(written < 0 || (size_t)written >= sizeof temp_path) return -1;
  if(length_bytes > MAXDWORD) return -1;
  HANDLE file = create_for_this_user_alone(temp_path);
  if(file == INVALID_HANDLE_VALUE) return -1;
  DWORD wrote = 0;
  bool is_whole =
    WriteFile(file, bytes, (DWORD)length_bytes, &wrote, NULL) != 0 &&
    wrote == length_bytes;
  is_whole = FlushFileBuffers(file) != 0 && is_whole;
  is_whole = CloseHandle(file) != 0 && is_whole;
  if(is_whole && file_write_windows_replace(temp_path, path) == 0) return 0;
  DeleteFileA(temp_path);
  return -1;
}

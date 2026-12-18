// app_identity.cpp -- see include/app_identity.h.
#include "core/app_identity.h"

#include "amidala_git.h"  // AMIDALA_VCS_COMMIT, from scripts/git_version.py
#include "core/board.h"
#include "version.h"

PUNDERCAN_APP_DESCRIPTOR(kAmidalaAppDesc, AMIDALA_NODE_NAME, AMIDALA_HW_MAJOR, AMIDALA_HW_MINOR_MIN,
                         AMIDALA_HW_MINOR_MAX, FIRMWARE_MAJOR, FIRMWARE_MINOR, FIRMWARE_PATCH,
                         AMIDALA_VCS_COMMIT);

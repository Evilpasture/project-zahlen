# Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
# SPDX-License-Identifier: GPL-3.0-or-later

# Domain-specific systems. These compose engine extensions but are deliberately
# not dependencies of the engine core.
#
# A single shipped client's own policy -- its object graph, its protocol client,
# its entrypoint -- is not a generalized gameplay construct and lives with that
# application under app/exec/ instead (see app/exec/ProjectLight/).
add_subdirectory(ALife)
add_subdirectory(FallbackScene)
add_subdirectory(Interaction)

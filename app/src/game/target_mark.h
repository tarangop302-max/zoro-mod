#ifndef TARGET_MARK_H
#define TARGET_MARK_H

#include <stdbool.h>
#include <stddef.h>

#include <thermite.h>

/* Target marking: tap Mark, then tap a snake to put a bullseye on it.
   Marks are shared through the team sync "tar" field as "skin_id_pattern",
   the same key the NTL mod uses. */

/* Draws the Mark button and the bullseyes, and handles taps. In-game only. */
void target_mark_draw(tenv* env);
/* A mark sent by a teammate. */
void target_mark_receive(const char* key);
/* Writes the next mark that is due to be shared, or an empty string. */
void target_mark_next_outgoing(char* out, size_t cap);

#endif

/* SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 * Copyright (c) 2026 David Gonzalez Martin. See LICENSE and LICENSING.md.
 *
 * The default script collects .text.unlikely.* first. Put buster-cc's
 * working code ahead of it and of the engine's own cold sections (#6775).
 * Keep the order within each group from the unity object, including the
 * back end's head and walk. engine.h puts the hot sweep pads inside it.
 */
SECTIONS
{
    .text.wf_hot : { *(.text.wf_hot_*) }

    /* Start afresh after the variable-sized hot pads. The pad.o .text
       precedes the driver's, so both ordinary and warm code move by the
       requested amount within a page. Leave archive members to ld. */
    .text.wf_warm ALIGN(4096) :
    {
        *(EXCLUDE_FILE (*:*) .text)
        *(.text.wf_warm_*)
    }
}
INSERT BEFORE .text;

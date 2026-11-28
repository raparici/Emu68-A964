/*
    Copyright © 2026 Ruben Aparicio (@raparici)

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

/* DE25-Nano: newlib's math.h without its log2() macro, which would rewrite a64/'s own log2(). */

#include_next <math.h>
#undef log2
#undef log2f

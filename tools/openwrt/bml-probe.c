/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <stdbool.h>
#include <stdio.h>
#include <beerocks/bml/bml.h>

int main(void)
{
    const char *version = bml_get_bml_version();
    if (!version || bml_ping(NULL) != -BML_RET_INVALID_ARGS) {
        return 1;
    }
    puts(version);
    return 0;
}

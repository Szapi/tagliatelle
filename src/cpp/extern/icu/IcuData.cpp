#include "unicode/utypes.h"

// ICU looks for its data under this symbol
extern "C" alignas(16) const unsigned char U_ICUDATA_ENTRY_POINT[] = {
#embed ICU_DATA_FILE
};

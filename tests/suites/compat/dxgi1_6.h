/* Tezhip's external test suites, X3 (tests/suites/README.md): <dxgi1_6.h>. DXGI's declarations are Tezhip's
 * header's (with the SDK data it leaves out), as <d3d11_4.h> gives them; an interface Tezhip's header
 * lacks (IDXGIOutput and later) is opaque, so a test using it does not compile (adapt.py records it). */
#include "d3d11_4.h"

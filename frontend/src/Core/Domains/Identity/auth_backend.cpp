#include "Core/Domains/Identity/auth_backend.h"

#include "Core/Domains/Identity/auth_client.h"
#ifdef ARCHIVIST_DEV_TOOLS
#include "Core/Domains/Identity/simulated_auth.h"
#endif

std::unique_ptr<AuthBackend> AuthBackend::create()
{
#ifdef ARCHIVIST_DEV_TOOLS
    if (SimulatedAuth::enabled()) {
        return std::make_unique<SimulatedAuth>(SimulatedAuth::defaultFile());
    }
#endif
    return std::make_unique<AuthClient>(AuthConfig::current());
}

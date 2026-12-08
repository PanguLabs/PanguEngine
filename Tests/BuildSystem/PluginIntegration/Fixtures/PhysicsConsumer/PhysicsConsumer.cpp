#include <PhysicsIdentity.h>
#include <PhysicsModule.h>

int main()
{
    const auto* definition = pg::fixture::QueryPhysics();
    return definition != nullptr && definition->Descriptor.Id == pg::fixture::kPhysicsId ? 0 : 1;
}

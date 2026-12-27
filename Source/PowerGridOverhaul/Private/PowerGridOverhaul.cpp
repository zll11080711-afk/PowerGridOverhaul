#include "Misc/CommandLine.h"
#include "Misc/EngineVersionComparison.h"
#include "CoreMinimal.h"
#include "Misc/EngineVersion.h"
#include "Modules/ModuleManager.h"

DEFINE_LOG_CATEGORY_STATIC(LogPGOBase,Log,All);

// Keep the dependency-facing module free of game and SML imports. The optional
// optimizer is deliberately not an automatic startup module.
class FPowerGridOverhaulModule final : public IModuleInterface
{
    void StartupModule() override
    {
        const FEngineVersion& V=FEngineVersion::Current();
        UE_LOG(LogPGOBase,Display,TEXT("PowerGridOverhaul 0.1.1 base loaded; engine %s"), *V.ToString());
        if (IsRunningCommandlet() || IsRunningDedicatedServer() ||
            FParse::Param(FCommandLine::Get(),TEXT("PGODisable")))
        {
            UE_LOG(LogPGOBase,Display,TEXT("Original circuit handling: optimizer disabled"));
            return;
        }
        if (V.GetMajor()!=ENGINE_MAJOR_VERSION || V.GetMinor()!=ENGINE_MINOR_VERSION)
        {
            UE_LOG(LogPGOBase,Warning,TEXT("Original circuit handling: engine series changed"));
            return;
        }
        EModuleLoadResult Result;
        if (!FModuleManager::Get().LoadModuleWithFailureReason(TEXT("PowerGridOverhaulRuntime"),Result))
            UE_LOG(LogPGOBase,Warning,TEXT("Original circuit handling: optimizer not loaded (%d)"),int(Result));
    }
};
IMPLEMENT_MODULE(FPowerGridOverhaulModule, PowerGridOverhaul)


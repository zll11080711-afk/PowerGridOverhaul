using UnrealBuildTool;
public class PowerGridOverhaul : ModuleRules
{
    public PowerGridOverhaul(ReadOnlyTargetRules Target) : base(Target)
    {
        PCHUsage = PCHUsageMode.NoPCHs;
        bUseUnity = false;
        bEnableExceptions = true;
        PublicDependencyModuleNames.AddRange(new[] { "Core" });
    }
}




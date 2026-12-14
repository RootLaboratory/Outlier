using UnrealBuildTool;

public class OutlierAnimGraph : ModuleRules
{
	public OutlierAnimGraph(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		PrivateDependencyModuleNames.AddRange(new[]
		{
			"AnimGraph", "BlueprintGraph", "Core", "CoreUObject", "Engine", "Outlier", "UnrealEd"
		});
	}
}

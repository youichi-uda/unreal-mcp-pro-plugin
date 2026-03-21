using UnrealBuildTool;

public class UnrealMCPPro : ModuleRules
{
    public UnrealMCPPro(ReadOnlyTargetRules Target) : base(Target)
    {
        PCHUsage = ModuleRules.PCHUsageMode.UseExplicitOrSharedPCHs;

        PublicDependencyModuleNames.AddRange(new string[]
        {
            "Core",
            "CoreUObject",
            "Engine",
            "InputCore",
            "WebSockets",
            "Json",
            "JsonUtilities"
        });

        PrivateDependencyModuleNames.AddRange(new string[]
        {
            "UnrealEd",
            "Slate",
            "SlateCore",
            "EditorStyle",
            "LevelEditor",
            "BlueprintGraph",
            "Kismet",
            "KismetCompiler",
            "AssetTools",
            "ContentBrowser",
            "MaterialEditor",
            "Landscape",
            "Foliage",
            "Niagara",
            "LevelSequence",
            "LevelSequenceEditor",
            "MovieScene",
            "Sequencer",
            "AnimGraph",
            "AnimationBlueprintLibrary",
            "AIModule",
            "NavigationSystem",
            "UMG",
            "UMGEditor",
            "PropertyEditor",
            "SourceControl",
            "AutomationController",
            "Projects",
            "EnhancedInput",
            "GameplayTags",
            "AudioEditor"
        });

        // Soft dependencies for optional modules
        PrivateIncludePathModuleNames.AddRange(new string[]
        {
            "PCG"
        });
    }
}

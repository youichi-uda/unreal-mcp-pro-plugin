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
            "GameplayTagsEditor",   // add_gameplay_tag writes the ini
            "AudioEditor",
            // 1.1.0: real implementations for previously guidance-only tools
            "PythonScriptPlugin",   // editor Python bridge (retarget_skeleton, execute_python output)
            "BehaviorTreeEditor",   // add_bt_node edits the BT graph
            "AIGraph",
            "MovieSceneTracks",     // Sequencer tracks / keys
            "PCG",                  // add_pcg_node / set_pcg_settings
            "NiagaraEditor",        // create/add Niagara systems and emitters
            "DataLayerEditor",      // set_actor_data_layer
            "ImageWrapper",         // import_heightmap (PNG)
            "RenderCore"            // FlushRenderingCommands for fresh viewport captures
        });

    }
}

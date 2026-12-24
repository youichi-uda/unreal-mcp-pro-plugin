#include "Commands/MCPTestingCommands.h"
#include "Commands/MCPEditorCommands.h"
#include "MCPCommandRouter.h"
#include "Editor.h"
#include "Engine/World.h"
#include "Misc/AutomationTest.h"
#include "IAutomationControllerModule.h"
#include "IAutomationControllerManager.h"
#include "IAutomationReport.h"
#include "Misc/Paths.h"
#include "Misc/PackageName.h"
#include "Containers/Ticker.h"
#include "CoreGlobals.h"
#include "FileHelpers.h"
#include <stdexcept>

// Module-level cache for the most recent test run
static FAutomationTestExecutionInfo GLastTestExecInfo;
static FString GLastTestRunName;
static bool GTestRunning = false;       // started here, latent commands still to do
static bool GHaveTestResult = false;    // GLastTestExecInfo comes from a test that ran to its end
static bool GLastTestPassed = false;
static FTSTicker::FDelegateHandle GTestTicker;

static void FinishTest()
{
    GTestRunning = false;
    // Somebody else (the Session Frontend) may have stopped our test in the meantime
    if (!GIsAutomationTesting) return;
    GLastTestPassed = FAutomationTestFramework::Get().StopTest(GLastTestExecInfo);
    GHaveTestResult = true;
}

static void AddTestResult(const TSharedPtr<FJsonObject>& Data)
{
    Data->SetBoolField(TEXT("running"), GTestRunning);
    Data->SetBoolField(TEXT("finished"), GHaveTestResult);
    if (!GHaveTestResult) return;   // no numbers: "0 errors" would read as passed

    Data->SetBoolField  (TEXT("passed"),        GLastTestPassed);
    Data->SetNumberField(TEXT("error_count"),   (double)GLastTestExecInfo.GetErrorTotal());
    Data->SetNumberField(TEXT("warning_count"), (double)GLastTestExecInfo.GetWarningTotal());
    TArray<TSharedPtr<FJsonValue>> EntryArr;
    for (const FAutomationExecutionEntry& Entry : GLastTestExecInfo.GetEntries())
    {
        TSharedPtr<FJsonObject> E = MakeShared<FJsonObject>();
        E->SetStringField(TEXT("message"),  Entry.Event.Message);
        E->SetStringField(TEXT("filename"), Entry.Filename);
        E->SetNumberField(TEXT("line"),     (double)Entry.LineNumber);
        EntryArr.Add(MakeShared<FJsonValueObject>(E));
    }
    Data->SetArrayField(TEXT("entries"), EntryArr);
}

void FMCPTestingCommands::Shutdown()
{
    // The ticker would call code that is gone
    if (GTestTicker.IsValid()) FTSTicker::GetCoreTicker().RemoveTicker(GTestTicker);
    GTestTicker.Reset();
    if (GTestRunning && GIsAutomationTesting && !IsEngineExitRequested())
    {
        FAutomationTestFramework::Get().DequeueAllCommands();   // StopTest() asserts while there are any
        FinishTest();
    }
    GTestRunning = false;
}

void FMCPTestingCommands::Register(TSharedRef<FMCPCommandRouter> Router)
{
    // -------------------------------------------------------------------------
    // list_automation_tests
    // -------------------------------------------------------------------------
    Router->Register(TEXT("list_automation_tests"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        const FString Filter = GetStr(Params, TEXT("filter"), TEXT(""));

        FAutomationTestFramework& Framework = FAutomationTestFramework::Get();

        TArray<FAutomationTestInfo> TestInfoList;
        Framework.GetValidTestNames(TestInfoList);

        TArray<TSharedPtr<FJsonValue>> TestArr;
        for (const FAutomationTestInfo& Info : TestInfoList)
        {
            const FString TestName = Info.GetTestName();

            if (!Filter.IsEmpty() && !TestName.Contains(Filter, ESearchCase::IgnoreCase))
                continue;

            TSharedPtr<FJsonObject> T = MakeShared<FJsonObject>();
            T->SetStringField(TEXT("name"),         TestName);
            T->SetStringField(TEXT("display_name"), Info.GetDisplayName());
            T->SetStringField(TEXT("parameter"),    Info.GetTestParameter());
            T->SetNumberField(TEXT("flags"),        (double)Info.GetTestFlags());
            TestArr.Add(MakeShared<FJsonValueObject>(T));
        }

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetArrayField (TEXT("tests"), TestArr);
        Data->SetNumberField(TEXT("count"), (double)TestArr.Num());
        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // run_automation_test
    // -------------------------------------------------------------------------
    Router->Register(TEXT("run_automation_test"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        const FString TestName = GetStr(Params, TEXT("test_name"), TEXT(""));
        if (TestName.IsEmpty()) throw std::runtime_error("test_name is required");

        FAutomationTestFramework& Framework = FAutomationTestFramework::Get();

        // Verify the test exists
        TArray<FAutomationTestInfo> TestInfoList;
        Framework.GetValidTestNames(TestInfoList);

        bool bFound = false;
        FString FullTestPath;
        for (const FAutomationTestInfo& Info : TestInfoList)
        {
            if (Info.GetTestName() == TestName || Info.GetDisplayName() == TestName)
            {
                bFound = true;
                FullTestPath = Info.GetTestName();
                break;
            }
        }
        if (!bFound)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Test not found: %s"), *TestName)));

        if (GTestRunning)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Test '%s' is still running; see get_test_results"), *GLastTestRunName)));
        if (GIsAutomationTesting)
            throw std::runtime_error("Another automation test is running (Session Frontend?). Wait until it ends");

        GLastTestRunName = FullTestPath;
        GLastTestExecInfo = FAutomationTestExecutionInfo();
        GHaveTestResult = false;

        Framework.StartTestByName(FullTestPath, 0);
        // The framework only logs why it does not start a test (Play In Editor, a slow task)
        if (!GIsAutomationTesting)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Test '%s' did not start: see the output log (tests cannot start during Play In Editor)"), *FullTestPath)));

        // Tests that open maps, wait or play leave latent commands, which need further frames.
        // StopTest() asserts, that is, takes the editor down, while there are any.
        if (Framework.ExecuteLatentCommands())
        {
            FinishTest();
        }
        else
        {
            GTestRunning = true;
            GTestTicker = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([](float) -> bool
            {
                if (GIsAutomationTesting && !FAutomationTestFramework::Get().ExecuteLatentCommands())
                    return true;   // again next frame
                FinishTest();
                return false;
            }));
        }

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("test_name"), FullTestPath);
        AddTestResult(Data);
        if (GTestRunning)
            Data->SetStringField(TEXT("note"), TEXT("The test goes on over the next frames. Call get_test_results until finished is true."));

        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // get_test_results
    // -------------------------------------------------------------------------
    Router->Register(TEXT("get_test_results"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("last_test"), GLastTestRunName);
        AddTestResult(Data);
        if (GLastTestRunName.IsEmpty())
            Data->SetStringField(TEXT("note"), TEXT("No test was run with run_automation_test in this session."));

        // If the automation controller module is loaded, expose any pending reports
        if (FModuleManager::Get().IsModuleLoaded(TEXT("AutomationController")))
        {
            IAutomationControllerModule& CtrlModule =
                FModuleManager::GetModuleChecked<IAutomationControllerModule>(TEXT("AutomationController"));
            IAutomationControllerManagerRef Ctrl = CtrlModule.GetAutomationController();
            const TArray<TSharedPtr<IAutomationReport>>& Reports = Ctrl->GetFilteredReports();

            TArray<TSharedPtr<FJsonValue>> ReportArr;
            for (const TSharedPtr<IAutomationReport>& Report : Reports)
            {
                if (!Report.IsValid()) continue;
                TSharedPtr<FJsonObject> R = MakeShared<FJsonObject>();
                R->SetStringField(TEXT("name"),    Report->GetDisplayName());
                R->SetBoolField  (TEXT("enabled"), Report->IsEnabled());
                ReportArr.Add(MakeShared<FJsonValueObject>(R));
            }
            Data->SetArrayField(TEXT("controller_reports"), ReportArr);
        }

        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // run_functional_test
    // -------------------------------------------------------------------------
    Router->Register(TEXT("run_functional_test"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE(TEXT("run_functional_test"));

        const FString MapPath = GetStr(Params, TEXT("map"), TEXT(""));
        if (MapPath.IsEmpty()) throw std::runtime_error("map is required");

        if (!GEditor) throw std::runtime_error("GEditor not available");

        // The server opens the map with load_level first. Opening it again would run its start twice, and stop here
        // when that marked it as changed, with the level before closed already.
        FString Wanted = FPackageName::ObjectPathToPackageName(MapPath);
        Wanted.RemoveFromEnd(TEXT(".umap"));
        const UWorld* Open = GetEditorWorld();
        if (!Open || !Open->GetOutermost()->GetName().Equals(Wanted, ESearchCase::IgnoreCase))
        {
            // LoadMap() with a path throws away unsaved changes without asking
            TArray<UPackage*> Dirty;
            FEditorFileUtils::GetDirtyWorldPackages(Dirty);
            if (Dirty.Num() > 0)
                throw std::runtime_error("The current level has unsaved changes. Call save_level first, or load_level with save_current=true or discard_unsaved=true.");
            if (!FEditorFileUtils::LoadMap(MapPath, false, true))
                throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Failed to load map: %s"), *MapPath)));
        }

        FRequestPlaySessionParams PIEParams;
        PIEParams.WorldType = EPlaySessionWorldType::PlayInEditor;
        GEditor->RequestPlaySession(PIEParams);
        FMCPEditorCommands::KeepRequestedPlaySessionTicking();

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("map"),    MapPath);
        Data->SetBoolField  (TEXT("started"), true);
        Data->SetStringField(TEXT("note"),
            TEXT("Only Play In Editor was started. Functional tests in the map do not start by themselves, and get_test_results does not know their results. Use run_automation_test with the test's name from list_automation_tests (Project.Functional Tests...)."));
        return SuccessWithData(Data);
    }));
}

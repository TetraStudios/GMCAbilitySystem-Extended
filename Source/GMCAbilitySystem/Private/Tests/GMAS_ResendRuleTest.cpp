// The server's "decided once" rule for re-sent client activations (VEH-I-46): an op is processed on the move it first
// reaches the server, on every read of that same move, and never on another move.

#include "Misc/AutomationTest.h"
#include "Utility/GMASBoundQueueV2.h"

#if WITH_AUTOMATION_WORKER

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGMASResendSeenRuleTest, "GMAS.Unit.Resend.SeenRule",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FGMASResendSeenRuleTest::RunTest(const FString&)
{
	TArray<FGMASSeenClientActivation> Seen;
	bool bFirst = false;
	const UObject* Owner = GetTransientPackage();   // stands in for the controller
	const auto Process = [&](int32 Op, double Move, bool bViaResend) { return FGMASBoundQueueV2::ShouldProcessClientActivation(Seen, Owner, Op, Move, bViaResend, bFirst) != nullptr; };

	TestTrue(TEXT("unseen: processed"), Process(-5, 1.0, false));
	TestTrue(TEXT("and recorded as the first sight"), bFirst);
	TestTrue(TEXT("same move again (sub-step, ancillary hand-off): processed"), Process(-5, 1.0, true));
	TestFalse(TEXT("not a first sight"), bFirst);
	TestFalse(TEXT("a copy on a later move: dropped"), Process(-5, 1.1, true));
	TestFalse(TEXT("an earlier move: dropped"), Process(-5, 0.9, false));

	TestTrue(TEXT("first reaching the server as a copy: processed"), Process(-6, 2.0, true));
	TestTrue(TEXT("and remembered as a copy"), Seen.Last().bViaResend);
	TestFalse(TEXT("its next copy: dropped"), Process(-6, 2.1, true));

	// A flood of refused presses (a fresh op every move at 300 FPS) must not push out a record whose copies still come.
	double Move = 2.0;
	for (int32 Op = -100; Op > -600; --Op) { Move += 1.0 / 300.0; Process(Op, Move, false); }
	TestFalse(TEXT("a copy 500 ops (1.7 s) later, inside the window: still dropped"), Process(-6, Move, true));
	TestTrue(TEXT("pruned by move time only"), Seen.Num() >= 500);
	TestTrue(TEXT("records older than the window are pruned"), Process(-9999, 2.0 + FGMASBoundQueueV2::SeenWindowSeconds + 5.0, false) && Seen.Num() == 1);
	// Keyed by owner: another client's op -6 (its numbering restarts at -1) is a different op.
	const UObject* OtherOwner = UObject::StaticClass();
	Owner = OtherOwner;
	TestTrue(TEXT("another owner's op with the same ID: processed"), Process(-6, Move, false));
	return true;
}

#endif

// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Ortwin Rose
#include <functional>
#include <memory>
#include <string>

#include "rose-events/AsyncEvent.h"

// ReSharper disable CppMemberFunctionMayBeStatic

// Due to conditional compilation, some functions are not used in all configurations.
// ReSharper disable CppClangTidyClangDiagnosticUnusedMemberFunction
// ReSharper disable CppDeclaratorNeverUsed

// ===========================================================================
// Compile-time checks of the event framework; not a gtest binary.
// CTest compiles this file once per CHECK_<name> (see CMakeLists.txt) and matches the diagnostic.
// Each CHECK_REJECT_* must fail with its diagnostic; CHECK_ACCEPT must compile.
// ===========================================================================

using namespace rose_events;

namespace
{

struct Point
{
   int x = 0;
   int y = 0;
};

struct Receiver
{
   void onInt(int) {}
   void onIntConst(int) const {}
   void onIntLvalue(int) & {}
   void onIntConstLvalue(int) const& noexcept {}
   void onString(std::string) {}
   void onOverloaded(int) {}
   void onOverloaded(double) {}
   void onOverloadedConst(int) const {}
   void onOverloadedConst(double) const {}
   void onAmbiguous(std::string) {}
   void onAmbiguous(const std::string&) {}
   void onPointRef(const Point&) {}
   void onPointRef(int) {}
};

struct DerivedReceiver : Receiver
{};

void onFree(int) {}
void onFree(double) {}
void onFreeAmbiguous(std::string) {}
void onFreeAmbiguous(const std::string&) {}

struct TrackedReceiver : std::enable_shared_from_this<TrackedReceiver>
{
   void onInt(int) {}
   void onIntConst(int) const {}
   void onIntLvalue(int) & {}
   void onConstString(const std::string&) {}
   void onOverloaded(int) {}
   void onOverloaded(double) {}
   void onOverloadedConst(int) const {}
   void onOverloadedConst(double) const {}
};

struct Unrelated
{};

struct ThrowingMove
{
   ThrowingMove() = default;
   ~ThrowingMove() = default;
   ThrowingMove(const ThrowingMove&) = default;

   // Intentionally not noexcept, to test that the event framework rejects throwing move constructors
   // ReSharper disable once CppSpecialFunctionWithoutNoexceptSpecification
   ThrowingMove(ThrowingMove&&) {}   // NOLINT

   ThrowingMove& operator=(const ThrowingMove&) = default;
   ThrowingMove& operator=(ThrowingMove&&) = default;
};

class Keyed
{
public:
   static std::shared_ptr<Keyed> create() { return std::make_shared<Keyed>(Passkey<Keyed> {}); }
   explicit Keyed(Passkey<Keyed>) {}
};

void check()
{
#if defined(CHECK_REJECT_EVENT_TRACKED)
   const auto receiver = std::make_shared<TrackedReceiver>();
   Event<void(int)> evt;
   auto sub = evt.subscribe(receiver, &TrackedReceiver::onInt);
#elif defined(CHECK_REJECT_EVENT_TRACKED_WEAK_PTR)
   const auto receiver = std::make_shared<TrackedReceiver>();
   Event<void(int)> evt;
   auto sub = evt.subscribe(std::weak_ptr(receiver), &TrackedReceiver::onInt);
#elif defined(CHECK_REJECT_DELEGATE_TRACKED)
   const auto receiver = std::make_shared<TrackedReceiver>();
   Delegate<void(int)> del;
   auto sub = del.subscribe(receiver, &TrackedReceiver::onInt);
#elif defined(CHECK_REJECT_EVENT_SIGNATURE)
   Event<void(int)> evt;
   auto sub = evt.subscribe(+[](double) {});
#elif defined(CHECK_REJECT_DELEGATE_RETURN_TYPE)
   Delegate<int()> del;
   auto sub = del.subscribe(+[]() -> long { return 0; });
#elif defined(CHECK_REJECT_WRITABLE_PARAMETER)
   AsyncEvent<void(std::string)> evt;
   auto sub = evt.subscribe(+[](std::string&) {});
#elif defined(CHECK_REJECT_COPY_OF_MOVE_ONLY_ARGUMENT)
   Delegate<void(const std::unique_ptr<int>&)> del;
   auto sub = del.subscribe([](std::unique_ptr<int>) {});
#elif defined(CHECK_REJECT_DELEGATE_GENERIC_RETURN_TYPE)
   Delegate<long(int)> del;
   auto sub = del.subscribe([](auto value) { return value; });
#elif defined(CHECK_REJECT_EVENT_SIGNATURE_WITH_RESULT)
   Event<double(double)> evt;
#elif defined(CHECK_REJECT_ASYNC_SIGNATURE_WITH_RESULT)
   AsyncEvent<double(double)> evt;
#elif defined(CHECK_REJECT_EVENT_RETURN_VALUE)
   struct Returning
   {
      bool onInt(int) { return true; }
   };
   Returning receiver;
   Event<void(int)> evt;
   auto sub = evt.subscribe(&receiver, &Returning::onInt);
#elif defined(CHECK_REJECT_ASYNC_GENERIC_RETURN_VALUE)
   AsyncEvent<void(int)> evt;
   auto sub = evt.subscribe([](auto value) { return value; });
#elif defined(CHECK_REJECT_TRACKED_GENERIC_RETURN_VALUE)
   const auto receiver = std::make_shared<TrackedReceiver>();
   AsyncEvent<void(int)> evt;
   auto sub = evt.subscribe(receiver, [](TrackedReceiver&, auto value) { return value; });
#elif defined(CHECK_REJECT_EXPLICIT_COPY_OF_ARGUMENT)
   struct ExplicitCopy
   {
      ExplicitCopy() = default;
      explicit ExplicitCopy(const ExplicitCopy&) = default;
   };
   Delegate<void(const ExplicitCopy&)> del;
   auto sub = del.subscribe([](ExplicitCopy) {});
#elif defined(CHECK_REJECT_MOVE_ONLY_HANDLER)
   Event<void(int)> evt;
   auto sub = evt.subscribe([owned = std::make_unique<int>()](int) {});
#elif defined(CHECK_REJECT_RVALUE_QUALIFIED_MEMBER)
   struct Temporary
   {
      void onInt(int) && {}
   };
   Temporary temporary;
   Event<void(int)> evt;
   auto sub = evt.subscribe(&temporary, &Temporary::onInt);
#elif defined(CHECK_REJECT_TRACKED_MEMBER_RETURN_TYPE)
   struct Returning : std::enable_shared_from_this<Returning>
   {
      bool onInt(int) { return true; }
   };
   const auto receiver = std::make_shared<Returning>();
   AsyncEvent<void(int)> evt;
   auto sub = evt.subscribe(receiver, &Returning::onInt);
#elif defined(CHECK_REJECT_EVENT_MOVE_ONLY)
   Event<void(std::unique_ptr<int>)> evt;
#elif defined(CHECK_REJECT_ASYNC_MOVE_ONLY)
   AsyncEvent<void(std::unique_ptr<int>)> evt;
#elif defined(CHECK_REJECT_EVENT_RVALUE_REF)
   Event<void(int&&)> evt;
#elif defined(CHECK_REJECT_ASYNC_WRITABLE_REF)
   AsyncEvent<void(int&)> evt;
#elif defined(CHECK_REJECT_ASYNC_CLASS_POINTER)
   AsyncEvent<void(Receiver*)> evt;
#elif defined(CHECK_REJECT_ASYNC_THROWING_MOVE)
   AsyncEvent<void(const ThrowingMove&)> evt;
#elif defined(CHECK_REJECT_TRACKED_WITHOUT_SHARED_FROM_THIS)
   Receiver receiver;
   AsyncEvent<void(int)> evt;
   auto sub = evt.subscribe(&receiver, &Receiver::onInt);
#elif defined(CHECK_REJECT_TRACKED_LAMBDA_WITHOUT_OBJECT)
   const auto receiver = std::make_shared<TrackedReceiver>();
   AsyncEvent<void(int)> evt;
   auto sub = evt.subscribe(receiver.get(), [](int) {});
#elif defined(CHECK_REJECT_TRACKED_LAMBDA_RETURN_TYPE)
   const auto receiver = std::make_shared<TrackedReceiver>();
   AsyncEvent<void()> evt;
   auto sub = evt.subscribe(receiver.get(), [](TrackedReceiver&) { return 1; });
#elif defined(CHECK_REJECT_MEMBER_OF_OTHER_CLASS)
   Unrelated unrelated;
   Event<void(int)> evt;
   auto sub = evt.subscribe(&unrelated, &Receiver::onInt);
#elif defined(CHECK_REJECT_SHARED_PTR_MEMBER_OF_OTHER_CLASS)
   AsyncEvent<void(int)> evt;
   auto sub = evt.subscribe(std::make_shared<Unrelated>(), &Receiver::onInt);
#elif defined(CHECK_REJECT_CONST_OBJECT_NON_CONST_MEMBER)
   const Receiver receiver;
   Event<void(int)> evt;
   auto sub = evt.subscribe(&receiver, &Receiver::onInt);
#elif defined(CHECK_REJECT_CONST_TRACKED_NON_CONST_MEMBER)
   const auto receiver = std::make_shared<const TrackedReceiver>();
   AsyncEvent<void(int)> evt;
   auto sub = evt.subscribe(receiver.get(), &TrackedReceiver::onInt);
#elif defined(CHECK_REJECT_AMBIGUOUS_OVERLOAD)
   Receiver receiver;
   Event<void(std::string)> evt;
   auto sub = evt.subscribe(&receiver, &Receiver::onAmbiguous);
#elif defined(CHECK_REJECT_AMBIGUOUS_FUNCTION_OVERLOAD)
   AsyncEvent<void(std::string)> evt;
   auto sub = evt.subscribe(onFreeAmbiguous);
#elif defined(CHECK_REJECT_NO_FITTING_OVERLOAD)
   Receiver receiver;
   Delegate<void(long)> del;
   auto sub = del.subscribe(&receiver, &Receiver::onOverloaded);
#elif defined(CHECK_REJECT_TRIVIALLY_COPYABLE_OVERLOAD_BY_REFERENCE)
   // The usual parameter list takes a trivially copyable type by value only
   Receiver receiver;
   Event<void(Point)> evt;
   auto sub = evt.subscribe(&receiver, &Receiver::onPointRef);
#elif defined(CHECK_REJECT_CONST_OBJECT_NON_CONST_OVERLOAD)
   const Receiver receiver;
   Event<void(int)> evt;
   auto sub = evt.subscribe(&receiver, &Receiver::onOverloaded);
#elif defined(CHECK_REJECT_PASSKEY_OUTSIDE)
   Keyed keyed(Passkey<Keyed> {});
#elif defined(CHECK_REJECT_PASSKEY_BRACES)
   Keyed keyed({});
#elif defined(CHECK_REJECT_PASSKEY_DERIVED)
   struct Thief : Keyed   // friendship is not inherited
   {
      static Passkey<Keyed> steal() { return Passkey<Keyed>(); }
   };
#elif defined(CHECK_ACCEPT)
   // The limits of the checks above, on the side that must keep compiling
   auto keyed = Keyed::create();
   AsyncEvent<void(const std::string&)> constRefEvent;
   auto constRefSub = constRefEvent.subscribe(+[](const std::string&) {});

   AsyncEvent<void(const char*)> cStringEvent;
   auto cStringSub = cStringEvent.subscribe(+[](const char*) {});

   AsyncEvent<void(int*)> intPointerEvent;
   auto intPointerSub = intPointerEvent.subscribe(+[](int*) {});

   AsyncEvent<void(std::reference_wrapper<Receiver>)> referenceEvent;
   auto referenceSub = referenceEvent.subscribe(+[](std::reference_wrapper<Receiver>) {});

   AsyncEvent<void(void (*)())> functionPointerEvent;
   auto functionPointerSub = functionPointerEvent.subscribe(+[](void (*)()) {});

   AsyncEvent<void(std::shared_ptr<int>)> sharedPtrEvent;
   auto genericSub = sharedPtrEvent.subscribe([](auto) {});

   const auto tracked = std::make_shared<TrackedReceiver>();
   AsyncEvent<void(int)> trackedEvent;
   auto trackedSub = trackedEvent.subscribe(tracked.get(), &TrackedReceiver::onInt);

   // A class without enable_shared_from_this, tracked through its shared_ptr or weak_ptr
   const auto held = std::make_shared<Receiver>();
   auto sharedSub = trackedEvent.subscribe(held, &Receiver::onInt);
   auto weakSub = trackedEvent.subscribe(std::weak_ptr(held), [](Receiver&, int) {});

   Receiver receiver;
   Event<void(int&)> refEvent;
   auto refSub = refEvent.subscribe(+[](int&) {});
   Event<void(int)> memberEvent;
   auto memberSub = memberEvent.subscribe(&receiver, &Receiver::onInt);

   Delegate<void(std::unique_ptr<int>)> moveOnlyDelegate;
   auto moveOnlySub = moveOnlyDelegate.subscribe(+[](std::unique_ptr<int>) {});

   // Lambdas, members, tracked objects and executors
   auto directLambdaSub = memberEvent.subscribe([](int) {});
   auto directMemberSub = memberEvent.subscribe(&receiver, &Receiver::onInt);
   Delegate<void(int)> directDelegate;
   auto directDelegateSub = directDelegate.subscribe(&receiver, &Receiver::onInt);
   auto directGenericSub = sharedPtrEvent.subscribe([](auto) {});
   auto directTrackedSub = trackedEvent.subscribe(tracked.get(), &TrackedReceiver::onInt);
   auto directSharedSub = trackedEvent.subscribe(held, [](Receiver&, int) {});
   auto directWeakSub = trackedEvent.subscribe(std::weak_ptr(held), &Receiver::onInt);
   const Executor executor = [](Task task) { task(); };
   auto directExecutorSub = trackedEvent.subscribe([](int) {}, executor);
   auto directTrackedExecutorSub = trackedEvent.subscribe(tracked, &TrackedReceiver::onInt, executor);

   // A const object with a const member function
   const Receiver constReceiver;
   auto constMemberSub = memberEvent.subscribe(&constReceiver, &Receiver::onIntConst);
   const std::shared_ptr<const TrackedReceiver> constTracked = tracked;
   auto constTrackedSub = trackedEvent.subscribe(constTracked.get(), &TrackedReceiver::onIntConst);
   auto constSharedSub = trackedEvent.subscribe(constTracked, &TrackedReceiver::onIntConst);

   // Members qualified & or const&
   auto lvalueSub = memberEvent.subscribe(&receiver, &Receiver::onIntLvalue);
   auto constLvalueSub = memberEvent.subscribe(&constReceiver, &Receiver::onIntConstLvalue);
   auto trackedLvalueSub = trackedEvent.subscribe(tracked.get(), &TrackedReceiver::onIntLvalue);

   // A parameter may take const T& for T, or T for const T&
   Event<void(const std::string&)> constRefStringEvent;
   auto byValueSub = constRefStringEvent.subscribe(&receiver, &Receiver::onString);
   AsyncEvent<void(std::string)> stringEvent;
   auto byConstRefSub = stringEvent.subscribe([](const std::string&) {});
   auto trackedByConstRefSub = stringEvent.subscribe(tracked, &TrackedReceiver::onConstString);
   auto trackedLambdaByValueSub = constRefEvent.subscribe(tracked, [](TrackedReceiver&, std::string) {});
   Delegate<void(std::unique_ptr<int>)> moveOnlyByConstRefDelegate;
   auto moveOnlyByConstRefSub = moveOnlyByConstRefDelegate.subscribe([](const std::unique_ptr<int>&) {});

   // Overloaded names, on every event and with every form of object
   auto overloadedFunctionSub = memberEvent.subscribe(onFree);
   auto overloadedMemberSub = memberEvent.subscribe(&receiver, &Receiver::onOverloaded);
   auto overloadedConstSub = memberEvent.subscribe(&constReceiver, &Receiver::onOverloadedConst);
   DerivedReceiver derived;
   auto overloadedBaseSub = memberEvent.subscribe(&derived, &DerivedReceiver::onOverloaded);
   auto overloadedDelegateFunctionSub = directDelegate.subscribe(onFree);
   auto overloadedDelegateMemberSub = directDelegate.subscribe(&receiver, &Receiver::onOverloaded);
   auto overloadedAsyncFunctionSub = trackedEvent.subscribe(onFree);
   auto overloadedAsyncExecutorSub = trackedEvent.subscribe(onFree, executor);
   auto overloadedTrackedSub = trackedEvent.subscribe(tracked.get(), &TrackedReceiver::onOverloaded);
   auto overloadedSharedSub = trackedEvent.subscribe(held, &Receiver::onOverloaded);
   auto overloadedWeakSub = trackedEvent.subscribe(std::weak_ptr(held), &Receiver::onOverloaded, executor);
   auto overloadedConstTrackedSub = trackedEvent.subscribe(constTracked, &TrackedReceiver::onOverloadedConst);
#endif
}

}   // namespace

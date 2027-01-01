// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Ortwin Rose
#include <atomic>
#include <chrono>
#include <exception>
#include <format>
#include <functional>
#include <iostream>
#include <latch>
#include <memory>
#include <source_location>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>
#include <gtest/gtest.h>

#include "JoiningThread.h"
#include "TestWarnings.h"
#include "Waiting.h"
#include "rose-events/Event.h"
#include "rose-events/Version.h"

// We disable some warnings, since this is unit-test code
ROSE_EVENTS_DISABLE_WARNING_PUSH
DISABLE_WARNING_GTEST_CORE_CHECK
ROSE_EVENTS_DISABLE_WARNINGNR(26440)   // ... can be declared 'noexcept'
ROSE_EVENTS_DISABLE_WARNINGNR(26456)   // ... hides a non-virtual operator=
ROSE_EVENTS_DISABLE_WARNINGNR(26457)   // use 'std::ignore =' to ignore return values

// ReSharper disable CppClangTidyClangDiagnosticUnusedMemberFunction

// ===========================================================================
// Unit-Tests for Delegate / Event / Subscription found in Event.h
// ===========================================================================

// For sake of simplicity, we will also use member functions that do not use
// any of the class' attributes. Silence warnings about this fact.
// ReSharper disable CppMemberFunctionMayBeStatic

using namespace rose_events;
using namespace std::chrono_literals;

namespace
{   // Anonymous namespace for internal linkage

int freeFuncInt1()
{
   return 12345;
}

double freeFuncDbl1(const int input)
{
   return input == 0 ? -1.0 : 99.0;
}

/// <summary>
/// Test move constructor of Delegate
/// Validates that moving a delegate transfers the handler correctly
/// </summary>
TEST(TestDelegate, MoveConstructor)
{
   // Create delegate with handler
   Delegate<int()> delegate1;
   const auto sub = delegate1.subscribe(&freeFuncInt1);
   EXPECT_FALSE(delegate1.empty());
   EXPECT_EQ(12345, delegate1());

   // Move construct new delegate
   Delegate<int()> delegate2 { std::move(delegate1) };

   // New delegate should work, the subscription moved along
   EXPECT_FALSE(delegate2.empty());
   EXPECT_EQ(12345, delegate2());
   // NOLINTNEXTLINE(bugprone-use-after-move) - checks the moved-from state
   EXPECT_TRUE(delegate1.empty());
}

/// <summary>
/// Test move assignment of Delegate
/// Validates that move assignment transfers the handler correctly
/// </summary>
TEST(TestDelegate, MoveAssignment)
{
   // Create two delegates
   Delegate<int()> delegate1;
   const auto sub1 = delegate1.subscribe(&freeFuncInt1);
   Delegate<double(int)> delegate2;
   const auto sub2 = delegate2.subscribe(&freeFuncDbl1);

   EXPECT_FALSE(delegate1.empty());
   EXPECT_FALSE(delegate2.empty());

   // Create empty delegate and move assign
   Delegate<int()> delegate3;
   EXPECT_TRUE(delegate3.empty());

   delegate3 = std::move(delegate1);
   EXPECT_FALSE(delegate3.empty());
   EXPECT_EQ(12345, delegate3());

   // Test self-move-assignment (edge case)
   auto& ref = delegate3;
   delegate3 = std::move(ref);
   EXPECT_FALSE(delegate3.empty());
   EXPECT_EQ(12345, delegate3());
}

/// <summary>
/// Test basic functionality of a Delegate
/// </summary>
TEST(TestDelegate, BasicTests)
{
   // Create an empty delegate
   Delegate<int()> delegate1;
   EXPECT_TRUE(delegate1.empty());

   // Subscribe a handler to it
   auto sub = delegate1.subscribe(&freeFuncInt1);
   EXPECT_FALSE(delegate1.empty());

   // Test call of handler
   EXPECT_EQ(12345, delegate1());

   // Unsubscribe the handler again
   sub.reset();
   EXPECT_TRUE(delegate1.empty());
   EXPECT_THROW(delegate1(), std::logic_error);

   // A const delegate can be called
   Delegate<double(int)> delegate2;
   const auto sub2 = delegate2.subscribe(&freeFuncDbl1);
   const auto& constDelegate = delegate2;
   EXPECT_FALSE(constDelegate.empty());
   EXPECT_DOUBLE_EQ(-1.0, constDelegate(0));
   EXPECT_DOUBLE_EQ(99, constDelegate(1));
}

std::unique_ptr<int> fMoveOnly(std::unique_ptr<int> ptr)
{
   return ptr;
}

/// <summary>
/// Test basic functionality of a Delegate
/// </summary>
TEST(TestDelegate, MoveOnlyTypes)
{
   // Create an empty delegate
   Delegate<std::unique_ptr<int>(std::unique_ptr<int>)> delegate1;
   EXPECT_TRUE(delegate1.empty());

   // Subscribe a handler to it
   auto sub = delegate1.subscribe(&fMoveOnly);
   EXPECT_FALSE(delegate1.empty());

   // Test call of handler
   const auto rc = delegate1(std::make_unique<int>(42));
   EXPECT_EQ(*rc, 42);

   // Unsubscribe the handler
   sub.reset();
   EXPECT_TRUE(delegate1.empty());
}

/// <summary>
/// Test proper handling of "empty" Delegates
/// </summary>
TEST(TestDelegate, TestEmptyDelegate)
{
   // Create an empty event-handler
   const Delegate<void(int)> d1;

   // With a void return type, it may be "called" (and does nothing)
   EXPECT_NO_THROW(d1(0));

   // Create an empty event-handler with return type (throws if called)
   const Delegate<int(int)> d2;
   EXPECT_THROW(d2(1), std::logic_error);
}

/// <summary>
/// Test using a lambda function as event-handler
/// </summary>
TEST(TestDelegate, TestLambda)
{
   // define lambda method (take the address of it)
   const auto lambdaFct = +[](int i) -> int { return ++i; };

   // Define delegate, and subscribe freestanding lambda function to it
   Delegate<int(int)> delegate1;
   auto sub = delegate1.subscribe(lambdaFct);
   EXPECT_EQ(101, delegate1(100));

   // Subscribe locally defined lambda to delegate
   sub = delegate1.subscribe(+[](const int i) { return i + 5; });
   EXPECT_EQ(205, delegate1(200));
}

TEST(TestDelegate, TestLambdaWithCapture)
{
   // Define lambda with capture
   int capturedValue = 100;
   const auto lambdaFct = [&capturedValue](int i) -> int { return i + capturedValue; };

   // Define delegate, and subscribe lambda function to it
   Delegate<int(int)> delegate1;
   auto sub = delegate1.subscribe(std::function(lambdaFct));
   EXPECT_EQ(105, delegate1(5));

   // Change captured value, and test again
   capturedValue = 200;
   EXPECT_EQ(205, delegate1(5));

   // A lambda with capture can be unsubscribed like any other handler
   sub.reset();
   EXPECT_TRUE(delegate1.empty());
}

// Some more complex parameter type to test move of parameters
// when delegate is invoked
class ComplexType
{
public:
   ComplexType() = default;
   explicit ComplexType(const int v) : myInt(v) {}

   // Prevent copies
   ComplexType(const ComplexType& obj) = delete;
   ComplexType& operator=(const ComplexType& obj) = delete;

   ComplexType(ComplexType&& obj) noexcept : myInt(obj.myInt), myVal(obj.myVal), myStr(std::move(obj.myStr))
   {}

   ComplexType& operator=(ComplexType&& obj) noexcept
   {
      myInt = obj.myInt;
      myVal = obj.myVal;
      myStr = std::move(obj.myStr);
      return *this;
   }

   ~ComplexType() = default;

   [[nodiscard]] int getInt() const noexcept { return myInt; }

private:
   int myInt { 99 };
   double myVal { 1.0 };
   std::string myStr { "This is an example string" };
};

// Class used to test Delegates with member functions
class TestClass
{
public:
   explicit TestClass(const int val) { myVal = val; }
   TestClass() = delete;

   // Method used as event-handler
   void fct0(int& val) { ++val; }

   // Method used as event-handler (test binding of const member functions)
   void fct0Const(int& val) const { ++val; }

   // Methods used with Delegate (return something)
   int fct1(int input) { return ++input; }
   [[nodiscard]] double fct2(const int in1, const double in2) const { return myVal + in1 + in2; }

   // Test complex parameters are moved, not copied
   int fct3(const int i, ComplexType&& p) const
   {
      const ComplexType local = std::move(p);
      return local.getInt() + i;
   }

   // Test calling class methods
   static int classMethod(const int i1, const int i2, const int i3) { return i1 + i2 + i3; }

private:
   int myVal { 0 };
};


/// <summary>
/// Test basic functionality of a Delegate referring to (class) methods
/// </summary>
TEST(TestDelegate, TestMemberFunctions)
{
   constexpr int InitialValue = 22;
   TestClass obj(InitialValue);

   // Bind method to delegate, and call it
   Delegate<int(int)> delegate1;
   const auto sub1 = delegate1.subscribe(&obj, &TestClass::fct1);
   EXPECT_FALSE(delegate1.empty());
   EXPECT_EQ(101, delegate1(100));

   // Bind const method to delegate, and call it
   Delegate<double(int, double)> d2;
   const auto sub2 = d2.subscribe(&obj, &TestClass::fct2);
   EXPECT_DOUBLE_EQ(150.5 + InitialValue, d2(100, 50.5));

   // Bind class method to delegate, and test it
   Delegate<int(int, int, int)> d3;
   const auto sub3 = d3.subscribe(TestClass::classMethod);
   EXPECT_FALSE(d3.empty());
   EXPECT_EQ(155, d3(100, 50, 5));
}

/// <summary>
/// Ensure illegal combinations of object and method pointer are prevented
/// </summary>
TEST(TestDelegate, InvalidHandlingOfMemberFunctions)
{
   TestClass* obj = nullptr;
   Delegate<int(int)> del;
   EXPECT_THROW(static_cast<void>(del.subscribe(obj, &TestClass::fct1)), std::logic_error);
}

/// <summary>
/// Test complex parameters are moved, not copied (used as performance test as well)
/// Performance metrics are recorded as test properties visible in VS Test Explorer
/// </summary>
TEST(TestDelegate, MovedParams)
{
   TestClass obj(42);
   Delegate<int(int, ComplexType&&)> delegate1;
   const auto sub = delegate1.subscribe(&obj, &TestClass::fct3);

   const auto start = std::chrono::steady_clock::now();
   constexpr int NumIter = 100000;
   for (int i = 0; i < NumIter; ++i) {
      EXPECT_EQ(83 + i, delegate1(i, ComplexType(83)));
   }

   // Record performance metrics as test properties (visible in VS Test Explorer)
   const auto totalMicroseconds =
      std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count();
   const double avgTimePerCall = static_cast<double>(totalMicroseconds) / NumIter;

   std::cout << "Average time per delegate call: " << avgTimePerCall << "[us]\n";

   // Results can be found e.g. in: out\build\x64-debug\UnitTests\XMLGoogleTestResults.xml
   RecordProperty("TotalIterations", NumIter);
   RecordProperty("TotalTime_us", totalMicroseconds);
   RecordProperty("AvgTimePerCall_us", avgTimePerCall);
}

/// <summary>
/// Test exception handling in Delegate
/// Exception should propagate to caller
/// </summary>
TEST(TestDelegate, TestException)
{
   // Free function that throws
   const auto throwingFunc = +[](const int val) -> int {
      if (val == 0) {
         throw std::runtime_error("Test exception");
      }
      return val * 2;
   };

   Delegate<int(int)> delegate1;
   const auto sub = delegate1.subscribe(throwingFunc);

   // Normal call should work
   EXPECT_EQ(10, delegate1(5));

   // Call that throws should propagate exception
   EXPECT_THROW(delegate1(0), std::runtime_error);

   // Delegate should still be usable after exception
   EXPECT_EQ(20, delegate1(10));
}

/// <summary>
/// Test Delegate with complex types (std::string, std::vector)
/// Validates proper handling of copyable complex types
/// </summary>
TEST(TestDelegate, TestComplexTypes)
{
   // Test with std::string parameter and return
   const auto stringFunc = +[](const std::string& input) -> std::string { return input + " processed"; };

   Delegate<std::string(const std::string&)> delegate1;
   const auto sub1 = delegate1.subscribe(stringFunc);
   EXPECT_EQ("test processed", delegate1("test"));

   // Test with std::vector
   const auto vectorFunc =
      +[](const std::vector<int>& input) -> int { return static_cast<int>(input.size()); };

   Delegate<int(const std::vector<int>&)> delegate2;
   const auto sub2 = delegate2.subscribe(vectorFunc);
   const std::vector<int> vec { 1, 2, 3, 4, 5 };
   EXPECT_EQ(5, delegate2(vec));

   // Test with mutable reference parameter
   const auto modifyString = +[](std::string& s) -> void { s += " modified"; };

   Delegate<void(std::string&)> delegate3;
   const auto sub3 = delegate3.subscribe(modifyString);
   std::string str = "test";
   delegate3(str);
   EXPECT_EQ("test modified", str);
}

/// <summary>
/// Test the Subscription decides whether the handler is called: once it is reset,
/// the delegate is empty, whatever happens to the handler's object afterward
/// </summary>
TEST(TestDelegate, ResetSubscriptionStopsCalls)
{
   class Counter
   {
   public:
      int count = 0;
      int increment(const int val) { return ++count + val; }
   };

   auto obj = std::make_unique<Counter>();
   Delegate<int(int)> delegate1;
   auto sub = delegate1.subscribe(obj.get(), &Counter::increment);

   EXPECT_EQ(11, delegate1(10));   // count=1, result=1+10
   EXPECT_EQ(12, delegate1(10));   // count=2, result=2+10

   // Unsubscribe, then destroy the object
   sub.reset();
   obj.reset();

   EXPECT_TRUE(delegate1.empty());
   EXPECT_THROW(delegate1(10), std::logic_error);
}

/// <summary>
/// Test resubscribing a Delegate
/// Validates replacing handlers; the replaced Subscription no longer affects the Delegate
/// </summary>
TEST(TestDelegate, TestReassignment)
{
   const auto func1 = +[](const int val) -> int { return val * 2; };
   const auto func2 = +[](const int val) -> int { return val * 3; };

   Delegate<int(int)> delegate1;

   // Subscribe first handler
   auto sub1 = delegate1.subscribe(func1);
   EXPECT_EQ(10, delegate1(5));

   // Replace it with a different handler
   auto sub2 = delegate1.subscribe(func2);
   EXPECT_EQ(15, delegate1(5));   // New handler: 5*3

   // Resetting the replaced subscription leaves the current one in place
   sub1.reset();
   EXPECT_FALSE(delegate1.empty());
   EXPECT_EQ(15, delegate1(5));

   // Test switching from free function to member function
   TestClass obj(100);
   // ReSharper disable once CppAssignedValueIsNeverUsed - Subscription has to be kept alive
   sub2 = delegate1.subscribe(&obj, &TestClass::fct1);
   EXPECT_EQ(6, delegate1(5));   // fct1 returns input+1

   // Test switching back to lambda
   sub2 = delegate1.subscribe(func1);
   EXPECT_EQ(10, delegate1(5));

   // Unsubscribe and subscribe again
   sub2.reset();
   EXPECT_TRUE(delegate1.empty());
   sub2 = delegate1.subscribe(func2);
   EXPECT_FALSE(delegate1.empty());
   EXPECT_EQ(15, delegate1(5));
}

/// <summary>
/// Test Delegate with reference return types
/// Validates proper handling of reference returns
/// </summary>
TEST(TestDelegate, TestReferenceReturnTypes)
{
   // Test returning reference to static data
   auto getStringRef = +[]() -> const std::string& {
      static std::string data = "static string";
      return data;
   };

   Delegate<const std::string&()> delegate1;
   const auto sub1 = delegate1.subscribe(getStringRef);

   const std::string& result = delegate1();
   EXPECT_EQ("static string", result);

   // Test returning reference via member function
   class DataHolder
   {
   public:
      std::string data = "member data";
      std::string& getData() { return data; }
   };

   DataHolder holder;
   Delegate<std::string&()> delegate2;
   const auto sub2 = delegate2.subscribe(&holder, &DataHolder::getData);

   std::string& dataRef = delegate2();
   EXPECT_EQ("member data", dataRef);

   // Modify through reference
   dataRef = "modified";
   EXPECT_EQ("modified", holder.data);
}

/// <summary>
/// Test Delegate with multiple parameter types
/// Validates proper forwarding of multiple arguments
/// </summary>
TEST(TestDelegate, TestMultipleParameters)
{
   // Test with three different parameter types
   const auto multiParam = +[](int a, double b, const std::string& c) -> std::string {
      return c + ":" + std::to_string(a) + ":" + std::to_string(b);
   };

   Delegate<std::string(int, double, const std::string&)> delegate1;
   const auto sub1 = delegate1.subscribe(multiParam);

   EXPECT_EQ("test:42:3.140000", delegate1(42, 3.14, "test"));

   // Test with member function and multiple parameters
   TestClass obj(100);
   Delegate<double(int, double)> delegate2;
   const auto sub2 = delegate2.subscribe(&obj, &TestClass::fct2);

   EXPECT_DOUBLE_EQ(250.5, delegate2(100, 50.5));   // 100 + 100 + 50.5
}

/// <summary>
/// Test switching between all handler types
/// Validates Delegate can hold any handler type and switch between them
/// </summary>
TEST(TestDelegate, TestAllHandlerTypes)
{
   // Test with delegate expecting int(int) signature
   Delegate<int(int)> delegate1;

   // Stateless lambda
   const auto lambda = +[](int val) -> int { return val * 2; };
   auto sub1 = delegate1.subscribe(lambda);
   EXPECT_EQ(10, delegate1(5));

   // Member function
   TestClass obj(50);
   // ReSharper disable once CppAssignedValueIsNeverUsed - Subscription has to be kept alive
   sub1 = delegate1.subscribe(&obj, &TestClass::fct1);
   EXPECT_EQ(6, delegate1(5));

   // Stateful lambda
   // ReSharper disable once CppVariableCanBeMadeConstexpr - capture is intended here
   int multiplier = 10;
   sub1 = delegate1.subscribe(std::function([multiplier](int val) -> int { return val * multiplier; }));
   EXPECT_EQ(50, delegate1(5));

   // Test with delegate expecting int() signature (no parameters)
   Delegate<int()> delegate2;
   const auto sub2 = delegate2.subscribe(&freeFuncInt1);
   EXPECT_EQ(12345, delegate2());

   // Static class method with multiple parameters
   Delegate<int(int, int, int)> delegate3;
   const auto sub3 = delegate3.subscribe(TestClass::classMethod);
   EXPECT_EQ(15, delegate3(5, 6, 4));
}

/// <summary>
/// Test Delegate with void return type and various parameter combinations
/// </summary>
TEST(TestDelegate, TestVoidReturnType)
{
   // void with no parameters
   int counter = 0;
   auto incrementer = [&counter]() { ++counter; };

   Delegate<void()> delegate1;
   const auto sub1 = delegate1.subscribe(std::function(incrementer));
   delegate1();
   EXPECT_EQ(1, counter);
   delegate1();
   EXPECT_EQ(2, counter);

   // void with reference parameter
   const auto doubler = +[](int& val) { val *= 2; };
   Delegate<void(int&)> delegate2;
   const auto sub2 = delegate2.subscribe(doubler);

   int value = 5;
   delegate2(value);
   EXPECT_EQ(10, value);
   delegate2(value);
   EXPECT_EQ(20, value);
}


// Functions used as Event-Handlers (increment parameter to indicate they are called)
void freeFunc(int& val)
{
   ++val;
}

// Function that throws (test proper handling of exceptions from within Event-Handlers)
void freeFuncThrowing [[noreturn]] (int& val)
{
   ++val;
   throw std::logic_error("Test on exception thrown");
}

/// <summary>
/// Test move constructor of Event
/// Validates that moving an event transfers all handlers correctly
/// </summary>
TEST(TestEventEmitter, MoveConstructor)
{
   int numCalls = 0;
   Event<void(int&)> evt1;

   // Add handlers to evt1
   const auto sub1 = evt1.subscribe(&freeFunc);
   const auto sub2 = evt1.subscribe(+[](int& val) { val += 10; });
   EXPECT_EQ(2, evt1.numHandlers());

   // Move construct new event
   Event<void(int&)> evt2 { std::move(evt1) };

   // New event should have the handlers
   EXPECT_EQ(2, evt2.numHandlers());

   // Original event should be empty (moved-from state)
   // NOLINTNEXTLINE(bugprone-use-after-move) - checks the moved-from state
   EXPECT_TRUE(evt1.empty());

   // New event should work correctly
   evt2(numCalls);
   EXPECT_EQ(11, numCalls);   // 1 + 10
}

/// <summary>
/// Test move assignment of Event
/// Validates that move assignment transfers all handlers correctly
/// </summary>
TEST(TestEventEmitter, MoveAssignment)
{
   int numCalls = 0;
   Event<void(int&)> evt1;
   Event<void(int&)> evt2;

   // Add handlers to evt1
   const auto sub1 = evt1.subscribe(&freeFunc);
   const auto sub2 = evt1.subscribe(+[](int& val) { val += 10; });
   EXPECT_EQ(2, evt1.numHandlers());

   // Add different handler to evt2
   const auto sub3 = evt2.subscribe(+[](int& val) { val += 100; });
   EXPECT_EQ(1, evt2.numHandlers());

   // Move assign evt1 to evt2
   evt2 = std::move(evt1);

   // evt2 should now have evt1's handlers
   EXPECT_EQ(2, evt2.numHandlers());

   // evt1 should be empty (moved-from state)
   // NOLINTNEXTLINE(bugprone-use-after-move) - checks the moved-from state
   EXPECT_TRUE(evt1.empty());

   // evt2 should work correctly with evt1's original handlers
   evt2(numCalls);
   EXPECT_EQ(11, numCalls);   // 1 + 10

   // Test self-move-assignment (edge case)
   auto& ref = evt2;
   evt2 = std::move(ref);
   EXPECT_EQ(2, evt2.numHandlers());

   numCalls = 0;
   evt2(numCalls);
   EXPECT_EQ(11, numCalls);
}

/// <summary>
/// Some basic tests for an Event-Emitter (may have multiple handlers attached)
/// </summary>
TEST(TestEventEmitter, BasicTests)
{
   int numCalls = 0;
   Event<void(int&)> evt1;
   EXPECT_TRUE(evt1.empty());

   // We can trigger an event without any handlers attached
   EXPECT_NO_THROW(evt1(numCalls));
   EXPECT_EQ(0, numCalls);

   // Attach a handler, and trigger it
   auto sub = evt1.subscribe(&freeFunc);
   EXPECT_EQ(1, evt1.numHandlers());
   EXPECT_FALSE(evt1.empty());
   evt1(numCalls);
   EXPECT_EQ(1, numCalls);

   // Detach the handler again
   sub.reset();
   EXPECT_EQ(0, evt1.numHandlers());
   EXPECT_TRUE(evt1.empty());

   evt1(numCalls);
   EXPECT_EQ(1, numCalls);
}

/// <summary>
/// Test Event-Emitter with multiple handlers of different type
/// </summary>
TEST(TestEventEmitter, TestMixedSubscribers)
{
   int numCalls = 0;
   Event<void(int&)> evt1;
   EXPECT_TRUE(evt1.empty());

   // Add free function as event-handler
   auto subFree = evt1.subscribe(&freeFunc);
   EXPECT_FALSE(evt1.empty());

   // Add member function as another handler
   TestClass obj(45);
   auto subMember = evt1.subscribe(&obj, &TestClass::fct0);
   EXPECT_EQ(2, evt1.numHandlers());

   // Trigger the event; should call 2 event-handlers
   evt1(numCalls);
   EXPECT_EQ(2, numCalls);

   // Detach method handler
   subMember.reset();
   EXPECT_EQ(1, evt1.numHandlers());

   // Trigger the event
   numCalls = 0;
   evt1(numCalls);
   EXPECT_EQ(1, numCalls);

   // Remove the remaining handler (implicitly releases memory allocated for it)
   subFree.reset();
   EXPECT_TRUE(evt1.empty());
}

/// <summary>
/// Each subscribe() is a subscription of its own, also for the same handler:
/// it is called once per subscription, and each unsubscribes on its own
/// </summary>
TEST(TestEventEmitter, SameHandlerTwiceIsTwoSubscriptions)
{
   Event<void(int&)> evt;
   TestClass obj(45);

   auto sub1 = evt.subscribe(&obj, &TestClass::fct0);
   const auto sub2 = evt.subscribe(&obj, &TestClass::fct0);
   EXPECT_EQ(2, evt.numHandlers());

   int numCalls = 0;
   evt(numCalls);
   EXPECT_EQ(2, numCalls);

   sub1.reset();
   EXPECT_EQ(1, evt.numHandlers());

   numCalls = 0;
   evt(numCalls);
   EXPECT_EQ(1, numCalls);
}

/// <summary>
/// Test proper handling of exceptions
/// </summary>
TEST(TestEventEmitter, TestException)
{
   int numCalls = 0;
   Event<void(int&)> evt;
   const auto sub1 = evt.subscribe(&freeFuncThrowing);
   const auto sub2 = evt.subscribe(&freeFunc);

   TestClass obj(45);
   const auto sub3 = evt.subscribe(&obj, &TestClass::fct0Const);

   // Test whether the exception is correctly thrown
   EXPECT_THROW(evt(numCalls), std::logic_error);

   // nevertheless, all handlers have been called
   EXPECT_EQ(3, numCalls);
}

/// <summary>
/// An exception not derived from std::exception reaches the emitter, after all handlers ran
/// </summary>
TEST(TestEventEmitter, NonStdExceptionCallsAllHandlers)
{
   int numCalls = 0;
   Event<void(int&)> evt;
   const auto sub1 = evt.subscribe(+[](int& calls) {
      ++calls;
      throw 42;   // NOLINT(bugprone-std-exception-baseclass)
   });
   const auto sub2 = evt.subscribe(&freeFunc);

   EXPECT_THROW(evt(numCalls), int);
   EXPECT_EQ(2, numCalls);
}

/// <summary>
/// Subscribing drops the subscriptions reset before, even if the event never emits
/// </summary>
TEST(TestEventEmitter, SubscribeReleasesResetSubscriptions)
{
   Event<void(int&)> evt;
   auto captured = std::make_shared<int>(0);

   // ReSharper disable once CppLambdaCaptureNeverUsed
   auto sub1 = evt.subscribe([captured](int&) {});
   sub1.reset();
   EXPECT_EQ(2, captured.use_count());   // the emitter still holds the reset subscription

   const auto sub2 = evt.subscribe(&freeFunc);

   EXPECT_EQ(1, captured.use_count());
}

/// <summary>
/// Test lambda with capture: called with the captured state, and unsubscribed like any other handler
/// </summary>
TEST(TestEventEmitter, TestLambdaWithCapture)
{
   // Define lambda with capture
   int capturedValue = 100;
   const auto lambdaFct = [&capturedValue](int& val) { val += capturedValue; };

   // Create an EventEmitter and add lambda with capture
   Event<void(int&)> evt;
   EXPECT_TRUE(evt.empty());

   auto sub = evt.subscribe(std::function(lambdaFct));
   EXPECT_EQ(1, evt.numHandlers());

   // Test: Lambda with capture executes correctly
   int testValue = 5;
   evt(testValue);
   EXPECT_EQ(105, testValue);

   // Test: Captured value changes are reflected in subsequent calls
   capturedValue = 200;
   testValue = 5;
   evt(testValue);
   EXPECT_EQ(205, testValue);

   // Test: Unsubscribe
   sub.reset();
   testValue = 5;
   evt(testValue);
   EXPECT_EQ(5, testValue);
   EXPECT_TRUE(evt.empty());
}


// Class used to test detaching from within an event-handler
class TestClass2 : public TestClass
{
public:
   TestClass2() : TestClass(99) {}
   TestClass2(const TestClass2& obj) = delete;
   TestClass2& operator=(const TestClass2& rhs) = delete;
   TestClass2(TestClass2&& obj) noexcept = delete;
   TestClass2& operator=(TestClass2&& rhs) noexcept = delete;
   ~TestClass2() = default;

   Event<void(int&)> evt;
   Subscription detachingSub;

   void detachingFunc(int& val)
   {
      ++val;
      detachingSub.reset();
   }
};

TEST(TestEventEmitter, TestDetachFromHandler)
{
   // Arrange test
   int numCalls = 0;
   TestClass2 obj;
   const auto sub1 = obj.evt.subscribe(&freeFunc);
   obj.detachingSub = obj.evt.subscribe(&obj, &TestClass2::detachingFunc);

   // Test using base-class method as event-handler
   const auto sub3 = obj.evt.subscribe(&obj, &TestClass::fct0Const);
   EXPECT_EQ(3, obj.evt.numHandlers());

   // Act; DetachFunc will de-register
   obj.evt(numCalls);

   // Assert
   EXPECT_EQ(3, numCalls);
   EXPECT_EQ(2, obj.evt.numHandlers());

   numCalls = 0;
   obj.evt(numCalls);
   EXPECT_EQ(2, numCalls);
}

/// <summary>
/// A Subscription destroyed with its owner unsubscribes: the owner's handler is not called anymore
/// </summary>
TEST(TestEventEmitter, DestroyedSubscriptionUnsubscribes)
{
   class Receiver
   {
   public:
      // Subscribed in the body: 'this' in the initializer list triggers MSVC C4355
      explicit Receiver(Event<void(int&)>& evt) { sub = evt.subscribe(this, &Receiver::onEvent); }
      void onEvent(int& val) { ++val; }

      // Rule of 6 - the handler stores this object's address
      Receiver(const Receiver&) = delete;
      Receiver& operator=(const Receiver&) = delete;
      Receiver(Receiver&&) noexcept = delete;
      Receiver& operator=(Receiver&&) noexcept = delete;
      ~Receiver() = default;

   private:
      Subscription sub;
   };

   int numCalls = 0;
   Event<void(int&)> evt;
   const auto subFree = evt.subscribe(&freeFunc);
   auto receiver = std::make_unique<Receiver>(evt);
   EXPECT_EQ(2, evt.numHandlers());

   evt(numCalls);
   EXPECT_EQ(2, numCalls);

   // Destroy the receiver => its handler should not be called anymore
   receiver.reset();
   EXPECT_EQ(1, evt.numHandlers());

   numCalls = 0;
   evt(numCalls);
   EXPECT_EQ(1, numCalls);
}

// ===========================================================================
// Comprehensive EventEmitter Tests - All Aspects
// ===========================================================================

// Helper functions for comprehensive tests
void handlerInt(int& counter)
{
   ++counter;
}
void handlerString(std::string& result)
{
   result += 'A';
}
void handlerMultiParam(int& counter, const std::string& text)
{
   counter += static_cast<int>(text.size());
}
void handlerThreeParam(int& a, double& b, std::string& c)
{
   ++a;
   b += 1.5;
   c += 'X';
}

// Test class for member function handlers
class ComprehensiveTestClass
{
public:
   int callCount = 0;
   void increment(int& counter)
   {
      ++counter;
      ++callCount;
   }
   void incrementConst(int& counter) const { ++counter; }
};

/// <summary>
/// Test stateless lambdas
/// </summary>
TEST(TestEventEmitter, StatelessLambdas)
{
   int counter = 0;
   Event<void(int&)> evt;

   const auto lambda10 = +[](int& val) { val += 10; };
   const auto lambda5 = +[](int& val) { val += 5; };

   // Stateless lambda using unary + operator (converts to function pointer)
   auto sub10 = evt.subscribe(lambda10);
   EXPECT_EQ(1, evt.numHandlers());

   evt(counter);
   EXPECT_EQ(10, counter);

   // Add another stateless lambda
   const auto sub5 = evt.subscribe(lambda5);
   EXPECT_EQ(2, evt.numHandlers());

   counter = 0;
   evt(counter);
   EXPECT_EQ(15, counter);

   // Unsubscribe stateless lambda
   sub10.reset();
   EXPECT_EQ(1, evt.numHandlers());

   counter = 0;
   evt(counter);
   EXPECT_EQ(5, counter);
}

/// <summary>
/// Test stateful lambdas (with capture), wrapped in std::function or passed directly
/// </summary>
TEST(TestEventEmitter, StatefulLambdas)
{
   int counter = 0;
   int captureValue = 100;

   Event<void(int&)> evt;

   // Stateful lambda (has capture), using std::function wrapper
   auto sub1 = evt.subscribe(std::function([captureValue](int& val) { val += captureValue; }));
   EXPECT_EQ(1, evt.numHandlers());

   evt(counter);
   EXPECT_EQ(100, counter);

   // Lambda with capture
   const auto sub2 = evt.subscribe([captureValue](int& val) { val += captureValue * 2; });
   EXPECT_EQ(2, evt.numHandlers());

   counter = 0;
   evt(counter);
   EXPECT_EQ(300, counter);   // 100 + 200

   // Unsubscribe the first one
   sub1.reset();
   EXPECT_EQ(1, evt.numHandlers());

   counter = 0;
   evt(counter);
   EXPECT_EQ(200, counter);
}

/// <summary>
/// Mutable, generic and noexcept lambdas are handlers too, and so is a lambda passed as a lvalue
/// </summary>
TEST(TestEventEmitter, LambdaVariants)
{
   Event<void(int&)> evt;

   // A mutable lambda keeps its state across calls
   const auto subMutable = evt.subscribe([calls = 0](int& val) mutable { val += ++calls; });

   // A generic lambda is called with the event's arguments
   const auto subGeneric = evt.subscribe([](auto& val) { val += 10; });

   const auto subNoexcept = evt.subscribe([](int& val) noexcept { val += 100; });

   const auto lambda = [](int& val) { val += 1000; };
   const auto subLvalue = evt.subscribe(lambda);

   int counter = 0;
   evt(counter);
   EXPECT_EQ(1111, counter);

   counter = 0;
   evt(counter);
   EXPECT_EQ(1112, counter);   // the mutable lambda adds 2 on its second call
}

/// <summary>
/// Test EventEmitter with multiple argument types
/// </summary>
TEST(TestEventEmitter, MultipleArguments)
{
   int counter = 0;
   std::string text = "Hello";

   Event<void(int&, const std::string&)> evt;

   // Add free function handler
   const auto sub1 = evt.subscribe(&handlerMultiParam);
   EXPECT_EQ(1, evt.numHandlers());

   evt(counter, text);
   EXPECT_EQ(5, counter);   // "Hello" has 5 characters

   // Add lambda handler
   const auto sub2 =
      evt.subscribe(+[](int& cnt, const std::string& str) { cnt += static_cast<int>(str.size()) * 2; });
   EXPECT_EQ(2, evt.numHandlers());

   counter = 0;
   evt(counter, text);
   EXPECT_EQ(15, counter);   // 5 + 10

   // Test with three parameters
   Event<void(int&, double&, std::string&)> evt3;
   const auto sub3 = evt3.subscribe(&handlerThreeParam);

   int a = 0;
   double b = 0.0;
   std::string c;

   evt3(a, b, c);
   EXPECT_EQ(1, a);
   EXPECT_DOUBLE_EQ(1.5, b);
   EXPECT_EQ("X", c);
}

/// <summary>
/// Test EventEmitter with const reference arguments
/// </summary>
TEST(TestEventEmitter, ConstReferenceArguments)
{
   std::string result;
   Event<void(const std::string&, std::string&)> evt;

   const auto sub =
      evt.subscribe(+[](const std::string& input, std::string& output) { output = input + " processed"; });

   evt("Test", result);
   EXPECT_EQ("Test processed", result);
}

/// <summary>
/// A handler moving from its by-value argument does not empty the argument of the next handler
/// </summary>
TEST(TestEventEmitter, ByValueArgumentReachesEveryHandler)
{
   const std::string text(100, 'x');   // beyond small-string optimization, so a move empties the source
   std::vector<std::string> received;
   Event<void(std::string)> evt;

   const auto sub1 = evt.subscribe([&received](std::string str) { received.push_back(std::move(str)); });
   const auto sub2 = evt.subscribe([&received](std::string str) { received.push_back(std::move(str)); });

   evt(std::string(text));

   EXPECT_EQ(std::vector<std::string>({ text, text }), received);
}

/// <summary>
/// Test basic string event handlers (using handlerString free function)
///
/// Gap Coverage:
/// - Free function with complex type (std::string&) - previously only tested int& with handlerInt
/// - Uses the previously unused handlerString() helper function
/// </summary>
TEST(TestEventEmitter, BasicStringHandlers)
{
   std::string result;
   Event<void(std::string&)> evt;

   // Add free function handler with string parameter
   auto subA = evt.subscribe(&handlerString);
   EXPECT_EQ(1, evt.numHandlers());

   evt(result);
   EXPECT_EQ("A", result);

   // Add another handler to test multiple handlers with string type
   const auto subB = evt.subscribe(+[](std::string& s) { s += 'B'; });
   EXPECT_EQ(2, evt.numHandlers());

   result.clear();
   evt(result);
   EXPECT_EQ("AB", result);

   // Unsubscribe the free function
   subA.reset();
   EXPECT_EQ(1, evt.numHandlers());

   result.clear();
   evt(result);
   EXPECT_EQ("B", result);

   // Re-subscribe: the handler is added at the end
   subA = evt.subscribe(&handlerString);
   EXPECT_EQ(2, evt.numHandlers());

   result.clear();
   evt(result);
   EXPECT_EQ("BA", result);   // handlerString added at end (after "B" handler)
}

/// <summary>
/// Test mixed handler types with string parameter
///
/// Gap Coverage:
/// - Combines handlerString (free function) with member functions and lambdas
/// - Validates all handler types work together with complex type parameters
/// - Tests ordering of different handler types with std::string&
/// - Completes the coverage matrix: [handler types] × [parameter types]
/// </summary>
TEST(TestEventEmitter, MixedHandlerTypesWithString)
{
   std::string result;
   Event<void(std::string&)> evt;

   const auto lambdaB = +[](std::string& s) { s += 'B'; };

   // Add various handler types with string parameter
   auto subA = evt.subscribe(&handlerString);   // Free function
   EXPECT_EQ(1, evt.numHandlers());

   // Add stateless lambda
   auto subB = evt.subscribe(lambdaB);
   EXPECT_EQ(2, evt.numHandlers());

   // Add member function handler
   class StringHandler
   {
   public:
      void append(std::string& s) const { s += 'C'; }
   };
   StringHandler obj;
   auto subC = evt.subscribe(&obj, &StringHandler::append);
   EXPECT_EQ(3, evt.numHandlers());

   // Trigger event - should call all handlers in order
   evt(result);
   EXPECT_EQ("ABC", result);

   // Unsubscribe each type individually
   subA.reset();
   EXPECT_EQ(2, evt.numHandlers());

   result.clear();
   evt(result);
   EXPECT_EQ("BC", result);

   subB.reset();
   EXPECT_EQ(1, evt.numHandlers());

   result.clear();
   evt(result);
   EXPECT_EQ("C", result);

   subC.reset();
   EXPECT_TRUE(evt.empty());
}

/// <summary>
/// Test multiple handlers of all types combined
/// </summary>
TEST(TestEventEmitter, AllHandlerTypesCombined)
{
   int counter = 0;
   Event<void(int&)> evt;

   auto lambda10 = +[](int& val) { val += 10; };

   // Free function
   auto subFree = evt.subscribe(&handlerInt);

   // Member function (raw pointer)
   ComprehensiveTestClass obj;
   auto subMember = evt.subscribe(&obj, &ComprehensiveTestClass::increment);

   // Const member function
   auto subConstMember = evt.subscribe(&obj, &ComprehensiveTestClass::incrementConst);

   // Stateless lambda
   auto subLambda = evt.subscribe(lambda10);

   // Stateful lambda via std::function
   int captureVal = 100;
   const auto subStateful = evt.subscribe(std::function([captureVal](int& val) { val += captureVal; }));

   EXPECT_EQ(5, evt.numHandlers());

   evt(counter);
   EXPECT_EQ(113, counter);   // 1 + 1 + 1 + 10 + 100
   EXPECT_EQ(1, obj.callCount);

   // Unsubscribe free function
   subFree.reset();
   EXPECT_EQ(4, evt.numHandlers());

   // Unsubscribe member function
   subMember.reset();
   EXPECT_EQ(3, evt.numHandlers());

   // Unsubscribe const member function
   subConstMember.reset();
   EXPECT_EQ(2, evt.numHandlers());

   // Unsubscribe stateless lambda
   subLambda.reset();
   EXPECT_EQ(1, evt.numHandlers());

   counter = 0;
   evt(counter);
   EXPECT_EQ(100, counter);   // Only stateful lambda remains
}

/// <summary>
/// Test subscribing handlers during event emission
/// </summary>
TEST(TestEventEmitter, SubscribeDuringEmission)
{
   int counter = 0;
   Event<void(int&)> evt;
   std::vector<Subscription> addedSubs;

   // Handler that subscribes another handler during emission
   const auto sub1 = evt.subscribe(+[](int& val) { val += 1; });

   // This captures the event by reference to subscribe during emission
   auto subscribingHandler = [&evt, &addedSubs](int& val) {
      val += 10;

      // Subscribe new handler during emission (should not be called in this emission)
      if (addedSubs.empty()) {
         addedSubs.push_back(evt.subscribe(+[](int& val2) { val2 += 100; }));
      }
   };

   const auto sub2 = evt.subscribe(std::function(subscribingHandler));
   EXPECT_EQ(2, evt.numHandlers());

   evt(counter);
   EXPECT_EQ(11, counter);            // 1 + 10 (new handler not called yet)
   EXPECT_EQ(3, evt.numHandlers());   // New handler was added

   // Second emission should call the new handler
   counter = 0;
   evt(counter);
   EXPECT_EQ(111, counter);   // 1 + 10 + 100
}

/// <summary>
/// A handler unsubscribed by an earlier handler of the same emission is not called anymore
/// </summary>
TEST(TestEventEmitter, ResetDuringEmissionSkipsLaterHandler)
{
   int counter = 0;
   Event<void(int&)> evt;
   Subscription laterSub;

   const auto sub1 = evt.subscribe(+[](int& val) { val += 1; });

   // Handler that unsubscribes the handler following it
   auto resettingHandler = [&laterSub](int& val) {
      val += 10;
      laterSub.reset();
   };

   const auto sub2 = evt.subscribe(std::function(resettingHandler));
   laterSub = evt.subscribe(+[](int& val) { val += 100; });

   EXPECT_EQ(3, evt.numHandlers());

   evt(counter);
   EXPECT_EQ(11, counter);   // 1 + 10: the third handler was unsubscribed before its turn

   EXPECT_EQ(2, evt.numHandlers());
}

/// A handler that unsubscribes the only handler leaves the event empty, also while its emission runs
TEST(TestEventEmitter, UnsubscribingTheOnlyHandlerDuringEmissionLeavesEventEmpty)
{
   Event<void()> evt;
   Subscription sub;
   size_t handlersSeen = 1;

   sub = evt.subscribe([&sub, &evt, &handlersSeen] {
      sub.reset();
      handlersSeen = evt.numHandlers();
   });
   evt();

   EXPECT_EQ(0U, handlersSeen);
   EXPECT_TRUE(evt.empty());
}

/// <summary>
/// Test exception handling with multiple handlers
/// </summary>
TEST(TestEventEmitter, ExceptionHandling_AllHandlersCalled)
{
   int counter = 0;
   Event<void(int&)> evt;

   const auto sub1 = evt.subscribe(+[](int& val) { val += 1; });

   const auto sub2 = evt.subscribe(+[](int&) { throw std::runtime_error("First exception"); });

   const auto sub3 = evt.subscribe(+[](int& val) { val += 10; });

   const auto sub4 = evt.subscribe(+[](int&) { throw std::logic_error("Second exception"); });

   const auto sub5 = evt.subscribe(+[](int& val) { val += 100; });

   // Last exception (logic_error) should be rethrown
   EXPECT_THROW(evt(counter), std::logic_error);

   // All handlers should have been called
   EXPECT_EQ(111, counter);   // 1 + 10 + 100
}

/// <summary>
/// Test with complex types (std::string)
/// </summary>
TEST(TestEventEmitter, ComplexTypes)
{
   std::string result;
   Event<void(std::string&)> evt;

   const auto sub1 = evt.subscribe(+[](std::string& s) { s += 'A'; });
   const auto sub2 = evt.subscribe(+[](std::string& s) { s += 'B'; });
   const auto sub3 = evt.subscribe(+[](std::string& s) { s += 'C'; });

   evt(result);
   EXPECT_EQ("ABC", result);

   // Test with const reference parameter
   Event<void(const std::string&)> evt2;
   int callCount = 0;

   const auto sub4 = evt2.subscribe(+[](const std::string&) { /* Just count */ });
   const auto sub5 =
      evt2.subscribe([&callCount](const std::string& s) { callCount += static_cast<int>(s.size()); });

   // ReSharper disable once CppVariableCanBeMadeConstexpr
   const std::string input = "Hello";
   evt2(input);
   // callCount should be 5 (length of "Hello")
   EXPECT_EQ(5, callCount);
}

/// <summary>
/// Test empty event emission (no handlers)
/// </summary>
TEST(TestEventEmitter, EmptyEventEmission)
{
   Event<void(int&)> evt;
   EXPECT_TRUE(evt.empty());

   int counter = 0;
   EXPECT_NO_THROW(evt(counter));
   EXPECT_EQ(0, counter);
}

/// <summary>
/// Test handler ordering (handlers called in registration order)
/// </summary>
TEST(TestEventEmitter, HandlerOrdering)
{
   std::string result;
   Event<void(std::string&)> evt;

   const auto sub1 = evt.subscribe(+[](std::string& s) { s += '1'; });
   const auto sub2 = evt.subscribe(+[](std::string& s) { s += '2'; });
   const auto sub3 = evt.subscribe(+[](std::string& s) { s += '3'; });
   const auto sub4 = evt.subscribe(+[](std::string& s) { s += '4'; });

   evt(result);
   EXPECT_EQ("1234", result);
}

/// <summary>
/// Subscriptions reset meanwhile are removed from the list of handlers
/// </summary>
TEST(TestEventEmitter, ResetSubscriptionsAreRemoved)
{
   int counter = 0;
   Event<void(int&)> evt;

   ComprehensiveTestClass obj1;
   ComprehensiveTestClass obj2;
   ComprehensiveTestClass obj3;

   auto sub1 = evt.subscribe(&obj1, &ComprehensiveTestClass::increment);
   auto sub2 = evt.subscribe(&obj2, &ComprehensiveTestClass::increment);
   auto sub3 = evt.subscribe(&obj3, &ComprehensiveTestClass::increment);
   EXPECT_EQ(3, evt.numHandlers());

   evt(counter);
   EXPECT_EQ(3, counter);

   sub1.reset();
   EXPECT_EQ(2, evt.numHandlers());

   counter = 0;
   evt(counter);
   EXPECT_EQ(2, counter);   // Only obj2 and obj3 called
   EXPECT_EQ(1, obj1.callCount);

   sub2.reset();
   sub3.reset();
   counter = 0;
   evt(counter);
   EXPECT_EQ(0, counter);
   EXPECT_TRUE(evt.empty());
}

/// <summary>
/// Test const-correctness of EventEmitter
/// Validates that const methods can emit events (mutable members working correctly)
/// </summary>
TEST(TestEventEmitter, ConstEventEmission)
{
   // Class with const method that emits event
   class EventSource
   {
   public:
      Event<void(int&)> valueChanged;

      EventSource() = default;
      EventSource(const EventSource& obj) = delete;
      EventSource(EventSource&& obj) noexcept = default;
      EventSource& operator=(const EventSource& rhs) = delete;
      EventSource& operator=(EventSource&& rhs) noexcept = default;
      ~EventSource() = default;

      // Const method emits event (logically const - notifying observers)
      void notifyObservers(int& value) const
      {
         valueChanged(value);   // Should compile (mutable members)
      }
   };

   EventSource source;
   int counter = 0;

   const auto sub1 = source.valueChanged.subscribe(+[](int& val) { val += 10; });
   const auto sub2 = source.valueChanged.subscribe(+[](int& val) { val += 20; });

   // Call const method that emits event
   source.notifyObservers(counter);
   EXPECT_EQ(30, counter);
}

/// <summary>
/// Handlers for the same function but different objects are separate subscriptions
/// </summary>
TEST(TestEventHandler, MemberFunctionDifferentObjects)
{
   class Counter
   {
   public:
      int count = 0;
      void increment(int& val)
      {
         ++count;
         ++val;
      }
   };

   Counter obj1;
   Counter obj2;

   Event<void(int&)> evt;
   auto sub1 = evt.subscribe(&obj1, &Counter::increment);
   const auto sub2 = evt.subscribe(&obj2, &Counter::increment);

   EXPECT_EQ(2, evt.numHandlers());

   int numCalls = 0;
   evt(numCalls);
   EXPECT_EQ(2, numCalls);
   EXPECT_EQ(1, obj1.count);
   EXPECT_EQ(1, obj2.count);

   // Unsubscribe only obj1's handler
   sub1.reset();
   EXPECT_EQ(1, evt.numHandlers());

   numCalls = 0;
   evt(numCalls);
   EXPECT_EQ(1, numCalls);
   EXPECT_EQ(1, obj1.count);   // Unchanged
   EXPECT_EQ(2, obj2.count);   // Incremented
}

/// <summary>
/// Handlers for the same object but different member functions are separate subscriptions
/// </summary>
TEST(TestEventHandler, MemberFunctionDifferentFunctions)
{
   class MultiHandler
   {
   public:
      int count1 = 0;
      int count2 = 0;
      void handler1(int& val)
      {
         ++count1;
         ++val;
      }
      void handler2(int& val)
      {
         ++count2;
         val += 10;
      }
   };

   MultiHandler obj;

   Event<void(int&)> evt;
   auto sub1 = evt.subscribe(&obj, &MultiHandler::handler1);
   const auto sub2 = evt.subscribe(&obj, &MultiHandler::handler2);

   EXPECT_EQ(2, evt.numHandlers());

   int numCalls = 0;
   evt(numCalls);
   EXPECT_EQ(11, numCalls);   // 1 + 10
   EXPECT_EQ(1, obj.count1);
   EXPECT_EQ(1, obj.count2);

   // Unsubscribe only handler1
   sub1.reset();
   EXPECT_EQ(1, evt.numHandlers());

   numCalls = 0;
   evt(numCalls);
   EXPECT_EQ(10, numCalls);
   EXPECT_EQ(1, obj.count1);   // Unchanged
   EXPECT_EQ(2, obj.count2);   // Incremented
}

// ===========================================================================
// Thread Safety Tests (basic verification)
// ===========================================================================

/// <summary>
/// Test concurrent access to Delegate
/// Validates thread-safe invocation
/// </summary>
TEST(TestDelegate, ThreadSafety)
{
   Delegate<int(int)> delegate1;
   const auto sub = delegate1.subscribe(+[](int val) { return val * 2; });

   std::atomic<int> successCount { 0 };
   constexpr int numThreads = 10;
   constexpr int numIterations = 1000;

   std::vector<JoiningThread> threads;
   threads.reserve(numThreads);

   for (int i = 0; i < numThreads; ++i) {
      threads.emplace_back([&delegate1, &successCount]() {
         for (int j = 0; j < numIterations; ++j) {
            const int result = delegate1(5);
            if (result == 10) {
               ++successCount;
            }
         }
      });
   }

   // The threads join when cleared
   threads.clear();

   // All invocations should have succeeded
   EXPECT_EQ(numThreads * numIterations, successCount);
}

/// <summary>
/// Test concurrent emission on Event
/// Validates thread-safe invocation
/// </summary>
TEST(TestEventEmitter, ThreadSafety)
{
   Event<void(std::atomic<int>&)> evt;
   std::atomic<int> counter { 0 };

   // Add initial handler
   const auto sub = evt.subscribe(+[](std::atomic<int>& cnt) { ++cnt; });

   constexpr int numEmitThreads = 5;
   constexpr int numEmissions = 100;

   std::vector<JoiningThread> threads;
   threads.reserve(numEmitThreads);

   // Multiple threads emit events concurrently
   for (int i = 0; i < numEmitThreads; ++i) {
      threads.emplace_back([&evt, &counter]() {
         for (int j = 0; j < numEmissions; ++j) {
            evt(counter);
         }
      });
   }

   // The threads join when cleared
   threads.clear();

   // All emissions should have been processed
   EXPECT_EQ(numEmitThreads * numEmissions, counter);
}

// ===========================================================================
// Subscription semantics and the guard clauses of the Event-Handler classes
// ===========================================================================

/// Target for the raw-pointer handlers.
class PlainTarget
{
public:
   PlainTarget() = default;
   ~PlainTarget() = default;

   void increment(int& val) { ++val; }

   // Rule of 6 - a handler stores the object's address, so copies and moves
   // would silently create a second identity for the same subscription
   PlainTarget(const PlainTarget&) = delete;
   PlainTarget& operator=(const PlainTarget&) = delete;
   PlainTarget(PlainTarget&&) noexcept = delete;
   PlainTarget& operator=(PlainTarget&&) noexcept = delete;
};

/// Argument that counts how often it is copied
class CopyCounter
{
public:
   explicit CopyCounter(int& copies) : myCopies(&copies) {}
   ~CopyCounter() = default;   // NOLINT(clang-diagnostic-unneeded-member-function)

   CopyCounter(const CopyCounter& obj) : myCopies(obj.myCopies) { ++*myCopies; }
   CopyCounter& operator=(const CopyCounter& rhs)   // NOLINT(bugprone-unhandled-self-assignment)
   {
      myCopies = rhs.myCopies;
      ++*myCopies;
      return *this;
   }
   CopyCounter(CopyCounter&&) noexcept = default;
   CopyCounter& operator=(CopyCounter&&) noexcept = default;

private:
   int* myCopies;
};

TEST(EventsTest, FreeHandlerRejectsNullFunctionPointer)
{
   using FreeFct = void (*)(int&);
   Event<void(int&)> evt;
   EXPECT_THROW(static_cast<void>(evt.subscribe(static_cast<FreeFct>(nullptr))), std::logic_error);
}

TEST(EventsTest, MemberHandlerRejectsNullMemberFunction)
{
   PlainTarget target;
   void (PlainTarget::*fct)(int&) = nullptr;
   Event<void(int&)> evt;

   EXPECT_THROW(static_cast<void>(evt.subscribe(&target, fct)), std::logic_error);
}

TEST(EventsTest, FunctionObjectHandlerRejectsEmptyStdFunction)
{
   const std::function<void(int&)> empty;
   Event<void(int&)> evt;
   EXPECT_THROW(static_cast<void>(evt.subscribe(empty)), std::logic_error);
}

/// A std::function passed as an lvalue is copied: its handler outlives the original
TEST(EventsTest, FunctionObjectHandlerCopiesStdFunction)
{
   Event<void(int&)> evt;
   Subscription sub;
   {
      const std::function<void(int&)> increment = [](int& val) { ++val; };
      sub = evt.subscribe(increment);
   }
   int value = 0;

   evt(value);

   EXPECT_EQ(1, value);
}

/// Each handler gets its own copy of a by-value argument; the last one receives the argument itself
TEST(EventsTest, EmissionCopiesArgumentForAllButTheLastHandler)
{
   Event<void(CopyCounter)> evt;
   int copies = 0;
   auto sub1 = evt.subscribe([](CopyCounter) {});

   evt(CopyCounter(copies));
   EXPECT_EQ(0, copies);

   auto sub2 = evt.subscribe([](CopyCounter) {});
   evt(CopyCounter(copies));
   EXPECT_EQ(1, copies);
}

/// A handler that takes a by-value argument as const T& reads the emission's object
TEST(EventsTest, ConstRefHandlersReceiveArgumentWithoutCopy)
{
   Event<void(CopyCounter)> evt;
   int copies = 0;
   auto sub1 = evt.subscribe([](const CopyCounter&) {});
   auto sub2 = evt.subscribe([](const auto&) {});

   evt(CopyCounter(copies));

   EXPECT_EQ(0, copies);
}

/// Beside a const T& handler, a by-value handler is copied to unless it is the last one
TEST(EventsTest, ByValueHandlerBesideConstRefHandlerCopiesUnlessLast)
{
   Event<void(CopyCounter)> evt;
   int copies = 0;
   auto sub1 = evt.subscribe([](CopyCounter) {});
   auto sub2 = evt.subscribe([](const CopyCounter&) {});
   auto sub3 = evt.subscribe([](CopyCounter) {});

   evt(CopyCounter(copies));

   EXPECT_EQ(1, copies);
}

/// A member function that takes a by-value argument as const T& reads the emission's object
TEST(EventsTest, ConstRefMemberHandlerReceivesArgumentWithoutCopy)
{
   struct Receiver
   {
      void onValue(const CopyCounter&) {}
   };
   Receiver receiver;
   Event<void(CopyCounter)> evt;
   int copies = 0;
   auto sub1 = evt.subscribe(&receiver, &Receiver::onValue);
   auto sub2 = evt.subscribe(&receiver, &Receiver::onValue);

   evt(CopyCounter(copies));

   EXPECT_EQ(0, copies);
}

/// A Delegate passes a by-value argument to a const T& handler without a copy
TEST(TestDelegate, ConstRefHandlerReceivesArgumentWithoutCopy)
{
   Delegate<int(CopyCounter)> delegate;
   int copies = 0;
   auto sub = delegate.subscribe([](const CopyCounter&) { return 1; });

   EXPECT_EQ(1, delegate(CopyCounter(copies)));
   EXPECT_EQ(0, copies);
}

/// Resetting a default-constructed or already reset Subscription does nothing
TEST(EventsTest, ResetOfEmptySubscriptionIsNoOp)
{
   Subscription sub;
   EXPECT_NO_THROW(sub.reset());

   Event<void(int&)> evt;
   PlainTarget target;
   sub = evt.subscribe(&target, &PlainTarget::increment);
   sub.reset();
   EXPECT_NO_THROW(sub.reset());
   EXPECT_TRUE(evt.empty());
}

/// Moving a Subscription keeps the handler subscribed; the moved-from one owns nothing
TEST(EventsTest, MovedSubscriptionKeepsHandlerSubscribed)
{
   Event<void(int&)> evt;
   PlainTarget target;

   auto sub1 = evt.subscribe(&target, &PlainTarget::increment);
   Subscription sub2 { std::move(sub1) };

   // NOLINTNEXTLINE(bugprone-use-after-move) - resetting a moved-from subscription does nothing
   sub1.reset();
   EXPECT_EQ(1, evt.numHandlers());

   int value = 0;
   evt(value);
   EXPECT_EQ(1, value);

   sub2.reset();
   EXPECT_TRUE(evt.empty());
}

/// Assigning a Subscription unsubscribes the handler it held before
TEST(EventsTest, MoveAssignmentUnsubscribesPreviousHandler)
{
   Event<void(int&)> evt;
   PlainTarget target;
   int value = 0;

   auto sub = evt.subscribe(&target, &PlainTarget::increment);
   sub = evt.subscribe(+[](int& val) { val += 10; });
   EXPECT_EQ(1, evt.numHandlers());

   evt(value);
   EXPECT_EQ(10, value);
}

/// Assigning a Subscription to itself keeps its handler subscribed
TEST(EventsTest, SelfMoveAssignmentKeepsHandlerSubscribed)
{
   Event<void(int&)> evt;
   PlainTarget target;
   int value = 0;

   auto sub = evt.subscribe(&target, &PlainTarget::increment);
   auto& same = sub;
   sub = std::move(same);
   EXPECT_EQ(1, evt.numHandlers());

   evt(value);
   EXPECT_EQ(1, value);
}

/// A Subscription may outlive its emitter; resetting it afterward is safe
TEST(EventsTest, SubscriptionOutlivesEmitter)
{
   PlainTarget target;
   Subscription sub;
   {
      Event<void(int&)> evt;
      sub = evt.subscribe(&target, &PlainTarget::increment);
   }
   EXPECT_NO_THROW(sub.reset());

   Subscription delegateSub;
   {
      Delegate<void(int&)> delegate1;
      delegateSub = delegate1.subscribe(&target, &PlainTarget::increment);
   }
   EXPECT_NO_THROW(delegateSub.reset());
}

/// reset() returns only after a call of the handler in progress on another thread has completed
TEST(EventsTest, ResetWaitsForCallInProgress)
{
   const ResetWaitWatch watch;
   Event<void()> evt;
   std::latch handlerStarted { 1 };
   std::latch handlerProceed { 1 };
   std::atomic<bool> handlerFinished { false };
   std::atomic<bool> resetReturned { false };

   auto sub = evt.subscribe([&handlerStarted, &handlerProceed, &handlerFinished]() {
      handlerStarted.count_down();
      handlerProceed.wait();
      handlerFinished = true;
   });

   JoiningThread emitter([&evt]() { evt(); });
   handlerStarted.wait();

   JoiningThread resetter([&sub, &resetReturned]() {
      sub.reset();
      resetReturned = true;
   });

   EXPECT_TRUE(watch.resetWaits());
   EXPECT_FALSE(resetReturned);

   handlerProceed.count_down();
   resetter.join();

   EXPECT_TRUE(handlerFinished);
   EXPECT_TRUE(evt.empty());
}

/// Destroying a Subscription outside any handler waits for the calls in progress, also after its
/// handler has reset it on another thread
TEST(EventsTest, DestructionWaitsForCallInProgressAfterHandlerResetItself)
{
   const ResetWaitWatch watch;
   Event<void()> evt;
   std::latch handlerStarted { 1 };
   std::latch handlerProceed { 1 };
   std::atomic<int> calls { 0 };
   std::atomic<bool> handlerFinished { false };
   std::atomic<bool> destructionReturned { false };

   auto sub = std::make_unique<Subscription>();
   Subscription* const own = sub.get();
   *sub = evt.subscribe([&handlerStarted, &handlerProceed, &calls, &handlerFinished, own]() {
      if (++calls == 1) {
         handlerStarted.count_down();
         handlerProceed.wait();
         handlerFinished = true;
      }
      else {
         own->reset();
      }
   });

   JoiningThread blocked([&evt]() { evt(); });
   handlerStarted.wait();

   // Inside its handler, the reset does not wait for the blocked call
   JoiningThread([&evt]() { evt(); }).join();
   EXPECT_FALSE(own->connected());

   JoiningThread destroyer([&sub, &destructionReturned]() {
      sub.reset();
      destructionReturned = true;
   });

   // A destruction returning now would let a receiver be freed under the running call
   EXPECT_TRUE(watch.resetWaits());
   EXPECT_FALSE(destructionReturned);

   handlerProceed.count_down();
   destroyer.join();
   EXPECT_TRUE(handlerFinished);
}

/// A handler running on two threads at once may reset its own Subscription on both
TEST(EventsTest, ConcurrentSelfResetsFromHandlerCalls)
{
   Event<void()> evt;
   std::atomic<int> arrived { 0 };
   auto sub = std::make_unique<Subscription>();
   Subscription* const own = sub.get();
   *sub = evt.subscribe([&arrived, own]() {
      ++arrived;
      EXPECT_TRUE(waitUntil([&arrived]() { return arrived.load() == 2; }));
      own->reset();
   });

   {
      JoiningThread one([&evt]() { evt(); });
      JoiningThread two([&evt]() { evt(); });
   }

   EXPECT_EQ(2, arrived);
   EXPECT_FALSE(own->connected());
   sub.reset();
}

/// Threads may subscribe to a moved-from Event at the same time; a reset of either subscription
/// still waits for the emission in progress
TEST(EventsTest, ConcurrentFirstSubscriptionsToMovedFromEventShareItsEmissions)
{
   constexpr int numRounds = 100;
   for (int round = 0; round < numRounds; ++round) {
      Event<void()> movedFrom;
      const Event<void()> movedTo(std::move(movedFrom));
      std::latch bothReady { 2 };
      std::latch handlerStarted { 1 };
      std::latch bothResetting { 2 };
      std::atomic<bool> blocked { false };
      std::atomic<bool> handlerFinished { false };
      std::atomic<int> returnedTooEarly { 0 };
      const auto blockOnce = [&blocked, &handlerStarted, &bothResetting, &handlerFinished]() {
         if (!blocked.exchange(true)) {
            handlerStarted.count_down();
            bothResetting.wait();
            // Gives a reset that does not wait the time to return; a correct one passes at any speed
            const auto end = std::chrono::steady_clock::now() + 20us;
            while (std::chrono::steady_clock::now() < end) {}
            handlerFinished = true;
         }
      };

      Subscription sub1;
      Subscription sub2;
      {
         // NOLINTBEGIN(bugprone-use-after-move) - the moved-from event is used again
         JoiningThread one([&]() {
            bothReady.arrive_and_wait();
            sub1 = movedFrom.subscribe(blockOnce);
         });
         JoiningThread two([&]() {
            bothReady.arrive_and_wait();
            sub2 = movedFrom.subscribe(blockOnce);
         });
      }
      {
         JoiningThread emitter([&movedFrom]() { movedFrom(); });
         // NOLINTEND(bugprone-use-after-move)
         handlerStarted.wait();

         const auto reset = [&bothResetting, &handlerFinished, &returnedTooEarly](Subscription& sub) {
            bothResetting.count_down();
            sub.reset();
            if (!handlerFinished) {
               ++returnedTooEarly;
            }
         };
         JoiningThread reset1([&reset, &sub1]() { reset(sub1); });
         JoiningThread reset2([&reset, &sub2]() { reset(sub2); });
      }

      // A reset returning too early waited on a tracker the emission does not use
      EXPECT_EQ(0, returnedTooEarly) << "round " << round;
   }
}

/// subscribe() does not wait for the handler it replaces; the replaced Subscription still does
TEST(EventsTest, ReplacedDelegateHandlerMayRunUntilItsSubscriptionIsReset)
{
   const ResetWaitWatch watch;
   Delegate<void()> delegate1;
   std::latch handlerStarted { 1 };
   std::latch handlerProceed { 1 };
   std::atomic<bool> handlerFinished { false };
   std::atomic<bool> resetReturned { false };
   int newHandlerCalls = 0;

   auto replacedSub = delegate1.subscribe([&handlerStarted, &handlerProceed, &handlerFinished]() {
      handlerStarted.count_down();
      handlerProceed.wait();
      handlerFinished = true;
   });

   JoiningThread caller([&delegate1]() { delegate1(); });
   handlerStarted.wait();

   // Would hang here if subscribe() waited for the running call
   const auto newSub = delegate1.subscribe([&newHandlerCalls]() { ++newHandlerCalls; });
   delegate1();
   EXPECT_EQ(1, newHandlerCalls);
   EXPECT_FALSE(handlerFinished);

   JoiningThread resetter([&replacedSub, &resetReturned]() {
      replacedSub.reset();
      resetReturned = true;
   });

   EXPECT_TRUE(watch.resetWaits());
   EXPECT_FALSE(resetReturned);

   handlerProceed.count_down();
   resetter.join();
   EXPECT_TRUE(handlerFinished);
}

/// Concurrent emissions may run the same handler at the same time: a handler that must not run
/// concurrently with itself locks a mutex of its own
TEST(EventsTest, HandlerRunsConcurrentlyWithItself)
{
   Event<void()> evt;
   std::atomic<int> arrived { 0 };
   std::atomic<int> metTheOther { 0 };

   // Both calls wait for each other. A framework that serialises the calls keeps the second one out
   // until the first has given up.
   const auto sub = evt.subscribe([&arrived, &metTheOther]() {
      ++arrived;
      if (waitUntil([&arrived]() { return arrived.load() == 2; })) {
         ++metTheOther;
      }
   });

   {
      JoiningThread one([&evt]() { evt(); });
      JoiningThread two([&evt]() { evt(); });
   }

   EXPECT_EQ(2, metTheOther);
}

/// A reset() within a handler does not wait for emissions on other threads. Two handlers that reset
/// each other's subscription, at the same time on two threads, both complete.
TEST(EventsTest, CrossedResetsFromHandlersComplete)
{
   // On a deadlock the blocked threads keep using it, so it is leaked on purpose then
   struct Scenario
   {
      Scenario() = default;
      // Rule of 6 - not copyable or movable: threads and handlers use it through its address
      Scenario(const Scenario&) = delete;
      Scenario& operator=(const Scenario&) = delete;
      Scenario(Scenario&&) = delete;
      Scenario& operator=(Scenario&&) = delete;
      ~Scenario() = default;

      Event<void()> evt1;
      Event<void()> evt2;
      Subscription sub1;
      Subscription sub2;
      std::atomic<bool> oneInHandler { false };
      std::atomic<bool> twoInHandler { false };
      std::atomic<int> finished { 0 };
   };
   auto scenario = std::make_unique<Scenario>();
   Scenario* const s = scenario.get();

   s->sub1 = s->evt1.subscribe([s]() {
      s->oneInHandler = true;
      EXPECT_TRUE(waitUntil([s]() { return s->twoInHandler.load(); }));
      s->sub2.reset();
   });
   s->sub2 = s->evt2.subscribe([s]() {
      s->twoInHandler = true;
      EXPECT_TRUE(waitUntil([s]() { return s->oneInHandler.load(); }));
      s->sub1.reset();
   });

   std::thread one([s]() {
      s->evt1();
      ++s->finished;
   });
   std::thread two([s]() {
      s->evt2();
      ++s->finished;
   });

   if (!waitUntil([s]() { return s->finished == 2; })) {
      ADD_FAILURE() << "The crossed resets deadlocked";
      one.detach();
      two.detach();
      (void)scenario.release();   // NOLINT(bugprone-unused-return-value) - leaked on purpose
      return;
   }
   one.join();
   two.join();
   EXPECT_FALSE(s->sub1.connected());
   EXPECT_FALSE(s->sub2.connected());
}

/// Emissions that never stop do not keep a reset() from returning
TEST(EventsTest, ResetIsNotStarvedByContinuousEmissions)
{
   Event<void()> evt;
   std::atomic<bool> stop { false };
   std::atomic<int> calls { 0 };
   std::atomic<bool> resetReturned { false };

   // Each call returns only once the other thread's next call has begun, so an emission is always in progress
   const auto permanent = evt.subscribe([&calls, &stop]() {
      const int call = ++calls;
      while (calls == call && !stop) {
         std::this_thread::yield();
      }
   });
   auto toReset = evt.subscribe([]() {});

   std::vector<JoiningThread> emitters;
   emitters.reserve(2);
   for (int i = 0; i < 2; ++i) {
      emitters.emplace_back([&evt, &stop]() {
         while (!stop) {
            evt();
         }
      });
   }
   const bool emitting = waitUntil([&calls]() { return calls >= 2; });

   JoiningThread resetter([&toReset, &resetReturned]() {
      toReset.reset();
      resetReturned = true;
   });
   const bool returnedWhileEmitting = waitUntil([&resetReturned]() { return resetReturned.load(); });

   // Stopping the emitters ends any wait, so the threads can be joined either way
   stop = true;
   EXPECT_TRUE(emitting);
   EXPECT_TRUE(returnedWhileEmitting);
}

/// A Subscription tells whether its handler may still be called
TEST(EventsTest, SubscriptionTellsWhetherConnected)
{
   Event<void()> evt;
   const Subscription none;
   EXPECT_FALSE(none.connected());

   auto sub = evt.subscribe([]() {});
   EXPECT_TRUE(sub.connected());

   sub.reset();
   EXPECT_FALSE(sub.connected());
}

/// Destroying the event releases the handler and its captures; the Subscription outlives it, disconnected
TEST(EventsTest, DestroyedEventReleasesHandler)
{
   auto capture = std::make_shared<int>(0);
   const std::weak_ptr<int> captured = capture;
   auto evt = std::make_unique<Event<void()>>();
   auto sub = evt->subscribe([capture]() { ++*capture; });
   capture.reset();

   evt.reset();

   EXPECT_TRUE(captured.expired());
   EXPECT_FALSE(sub.connected());
   sub.reset();
}

/// A handler may destroy its event: the emission still calls the remaining handlers
TEST(EventsTest, HandlerMayDestroyItsEvent)
{
   auto evt = std::make_unique<Event<void()>>();
   int laterCalls = 0;

   // More reset than connected handlers, so the emission meets disconnected ones after the destruction
   auto reset1 = evt->subscribe([]() {});
   auto reset2 = evt->subscribe([]() {});
   auto reset3 = evt->subscribe([]() {});
   const auto destroyer = evt->subscribe([&evt]() { evt.reset(); });
   const auto later = evt->subscribe([&laterCalls]() { ++laterCalls; });
   reset1.reset();
   reset2.reset();
   reset3.reset();

   (*evt)();

   EXPECT_EQ(nullptr, evt);
   EXPECT_EQ(1, laterCalls);
   EXPECT_FALSE(destroyer.connected());
   EXPECT_FALSE(later.connected());
}

/// The handler of a Delegate may destroy the Delegate; the call returns the handler's result
TEST(EventsTest, HandlerMayDestroyItsDelegate)
{
   auto delegate1 = std::make_unique<Delegate<int()>>();
   const auto sub = delegate1->subscribe([&delegate1]() {
      delegate1.reset();
      return 42;
   });

   EXPECT_EQ(42, (*delegate1)());

   EXPECT_EQ(nullptr, delegate1);
   EXPECT_FALSE(sub.connected());
}

/// An event in a std::vector that grows keeps its subscriptions, and each Subscription still unsubscribes
TEST(EventsTest, EventMovedByGrowingVectorKeepsSubscriptions)
{
   std::vector<Event<void()>> events(1);
   int calls = 0;
   auto sub = events[0].subscribe([&calls]() { ++calls; });

   events.resize(events.capacity() + 1);   // reallocates, so the event moves
   events[0]();
   EXPECT_EQ(1, calls);

   sub.reset();
   events[0]();
   EXPECT_EQ(1, calls);
   EXPECT_TRUE(events[0].empty());
}

/// A handler may grow the vector that holds its event: the emission still calls the remaining handlers
TEST(EventsTest, HandlerMayMoveItsEvent)
{
   std::vector<Event<void()>> events(1);
   int laterCalls = 0;
   auto grower = events[0].subscribe([&events]() { events.resize(events.capacity() + 1); });
   auto later = events[0].subscribe([&laterCalls]() { ++laterCalls; });

   events[0]();
   EXPECT_EQ(1, laterCalls);

   grower.reset();
   later.reset();
   EXPECT_TRUE(events[0].empty());
}

/// A Delegate in a std::vector that grows keeps its handler, which may grow the vector itself
TEST(EventsTest, DelegateMovedByGrowingVectorKeepsSubscription)
{
   std::vector<Delegate<int()>> delegates(1);
   auto sub = delegates[0].subscribe([&delegates]() {
      delegates.resize(delegates.capacity() + 1);
      return 42;
   });

   delegates.resize(delegates.capacity() + 1);
   EXPECT_EQ(42, delegates[0]());

   sub.reset();
   EXPECT_TRUE(delegates[0].empty());
}

namespace
{
Subscription theLateSubscription;

// Captured by a handler: subscribes to the event when the handler is destroyed
struct SubscribeOnDestruction
{
   Event<void()>* event;
   std::latch* started;
   std::latch* proceed;

   ~SubscribeOnDestruction()
   {
      theLateSubscription = event->subscribe([startedLatch = started, proceedLatch = proceed]() {
         startedLatch->count_down();
         proceedLatch->wait();
      });
   }

   SubscribeOnDestruction(Event<void()>* evt, std::latch* startedLatch, std::latch* proceedLatch)
      : event(evt), started(startedLatch), proceed(proceedLatch)
   {}
   SubscribeOnDestruction(const SubscribeOnDestruction&) = delete;
   SubscribeOnDestruction& operator=(const SubscribeOnDestruction&) = delete;
   SubscribeOnDestruction(SubscribeOnDestruction&&) = delete;
   SubscribeOnDestruction& operator=(SubscribeOnDestruction&&) = delete;
};
}   // namespace

/// A handler that move assignment destroys may subscribe to the assigned event: its reset() waits for
/// the event's emissions like any other
TEST(EventsTest, SubscriptionMadeDuringMoveAssignmentWaitsForEmissions)
{
   const ResetWaitWatch watch;
   Event<void()> target;
   Event<void()> source;
   std::latch started { 1 };
   std::latch proceed { 1 };
   std::atomic<bool> resetReturned { false };
   {
      auto trigger = std::make_shared<SubscribeOnDestruction>(&target, &started, &proceed);
      const auto dropped = target.subscribe([trigger]() {});
   }
   const auto kept = source.subscribe([]() {});

   target = std::move(source);   // destroys the dropped handler, which subscribes again
   JoiningThread emitter([&target]() { target(); });
   started.wait();
   JoiningThread resetter([&resetReturned]() {
      theLateSubscription.reset();
      resetReturned = true;
   });

   EXPECT_TRUE(watch.resetWaits());
   EXPECT_FALSE(resetReturned);

   proceed.count_down();
   resetter.join();
   EXPECT_TRUE(resetReturned);
}

/// A moved-from Event or Delegate has no handlers and may be used again
TEST(EventsTest, MovedFromEventsAreUsable)
{
   int calls = 0;
   Event<void()> evt1;
   const auto sub1 = evt1.subscribe([&calls]() { ++calls; });
   Event<void()> evt2 { std::move(evt1) };
   // NOLINTNEXTLINE(bugprone-use-after-move) - the moved-from event is used again
   EXPECT_TRUE(evt1.empty());
   const auto sub2 = evt1.subscribe([&calls]() { calls += 10; });
   evt1();
   evt2();
   EXPECT_EQ(11, calls);

   Delegate<int()> delegate1;
   const auto sub3 = delegate1.subscribe([]() { return 1; });
   Delegate<int()> delegate2 { std::move(delegate1) };
   // NOLINTNEXTLINE(bugprone-use-after-move) - the moved-from delegate is used again
   EXPECT_TRUE(delegate1.empty());
   const auto sub4 = delegate1.subscribe([]() { return 2; });
   EXPECT_EQ(2, delegate1());
   EXPECT_EQ(1, delegate2());
}

/// Replacing a Delegate's handler releases the old one once no call runs; its Subscription is disconnected
TEST(EventsTest, ReplacedDelegateHandlerIsReleased)
{
   auto capture = std::make_shared<int>(0);
   const std::weak_ptr<int> captured = capture;
   Delegate<void()> delegate1;
   const auto oldSub = delegate1.subscribe([capture]() { ++*capture; });
   capture.reset();

   const auto newSub = delegate1.subscribe([]() {});

   EXPECT_TRUE(captured.expired());
   EXPECT_FALSE(oldSub.connected());
   EXPECT_TRUE(newSub.connected());
}

/// The list releases a dropped handler after its lock, so the destructor of a capture may use the event
TEST(EventsTest, DroppedHandlerIsReleasedOutsideTheListLock)
{
   // On a deadlock the blocked thread keeps using it, so it is leaked on purpose then
   struct Scenario
   {
      Scenario() = default;
      // Rule of 6 - not copyable or movable: threads and handlers use it through its address
      Scenario(const Scenario&) = delete;
      Scenario& operator=(const Scenario&) = delete;
      Scenario(Scenario&&) = delete;
      Scenario& operator=(Scenario&&) = delete;
      ~Scenario() = default;

      Event<void()> evt;
      std::atomic<bool> captureDestroyed { false };
      std::atomic<bool> finished { false };
   };
   auto scenario = std::make_unique<Scenario>();
   Scenario* const s = scenario.get();

   std::thread worker([s]() {
      // Runs its deleter when the last copy of the capture goes
      std::shared_ptr<void> capture(nullptr, [s](void*) {
         (void)s->evt.numHandlers();
         s->captureDestroyed = true;
      });
      auto sub = s->evt.subscribe([capture]() {});
      capture.reset();
      sub.reset();

      // Drops the connection, which holds the last copy of the capture
      (void)s->evt.numHandlers();
      s->finished = true;
   });

   if (!waitUntil([s]() { return s->finished.load(); })) {
      ADD_FAILURE() << "Releasing the handler deadlocked on the list's lock";
      worker.detach();
      (void)scenario.release();   // NOLINT(bugprone-unused-return-value) - leaked on purpose
      return;
   }
   worker.join();
   EXPECT_TRUE(s->captureDestroyed);
}

/// Handlers A and B both emit their event again (requirement 11), while two threads emit it.
/// Thread 2 has passed A and re-emits from B; thread 1 re-emits from A meanwhile.
/// Both emissions must complete: neither thread may wait for the handler the other one runs.
TEST(EventsTest, ConcurrentReEmissionFromTwoHandlersCompletes)
{
   constexpr int Nested = 0;
   constexpr int ThreadOne = 1;
   constexpr int ThreadTwo = 2;

   // On a deadlock the blocked threads keep using it, so it is leaked on purpose then
   struct Scenario
   {
      Scenario() = default;
      // Rule of 6 - not copyable or movable: threads and handlers use it through its address
      Scenario(const Scenario&) = delete;
      Scenario& operator=(const Scenario&) = delete;
      Scenario(Scenario&&) = delete;
      Scenario& operator=(Scenario&&) = delete;
      ~Scenario() = default;

      Event<void(int)> evt;
      std::atomic<bool> threadOneInA { false };
      std::atomic<bool> threadTwoInB { false };
      std::atomic<int> callsA { 0 };
      std::atomic<int> callsB { 0 };
      std::atomic<int> finished { 0 };
      Subscription subA;
      Subscription subB;
   };
   auto scenario = std::make_unique<Scenario>();
   Scenario* const s = scenario.get();

   // Subscribed first, so each emission calls A before B
   s->subA = s->evt.subscribe([s](const int emitter) {
      ++s->callsA;
      if (emitter == ThreadOne) {
         s->threadOneInA = true;
         s->evt(Nested);
      }
   });
   s->subB = s->evt.subscribe([s](const int emitter) {
      ++s->callsB;
      if (emitter == ThreadTwo) {
         s->threadTwoInB = true;
         EXPECT_TRUE(waitUntil([s]() { return s->threadOneInA.load(); }));
         s->evt(Nested);
      }
   });

   std::thread two([s]() {
      s->evt(ThreadTwo);
      ++s->finished;
   });
   EXPECT_TRUE(waitUntil([s]() { return s->threadTwoInB.load(); }));

   std::thread one([s]() {
      s->evt(ThreadOne);
      ++s->finished;
   });

   if (!waitUntil([s]() { return s->finished == 2; })) {
      ADD_FAILURE() << "The two re-emitting threads deadlocked";
      one.detach();
      two.detach();
      (void)scenario.release();   // NOLINT(bugprone-unused-return-value) - leaked on purpose
      return;
   }
   one.join();
   two.join();

   // Each thread's emission and each nested emission reach both handlers
   EXPECT_EQ(4, s->callsA);
   EXPECT_EQ(4, s->callsB);
}

/// Concurrent subscribe, reset and emission; run under ThreadSanitizer
TEST(EventsTest, ConcurrentSubscribeResetAndEmit)
{
   Event<void(std::atomic<int>&)> evt;
   std::atomic<int> counter { 0 };
   std::atomic<bool> stop { false };

   const auto permanentSub = evt.subscribe(+[](std::atomic<int>& cnt) { ++cnt; });

   JoiningThread emitter([&evt, &counter, &stop]() {
      while (!stop) {
         evt(counter);
      }
   });

   // The loop must overlap with emissions, so wait until the emitter is running
   while (counter == 0) {
      std::this_thread::yield();
   }

   for (int i = 0; i < 200; ++i) {
      auto sub = evt.subscribe(+[](std::atomic<int>& cnt) { ++cnt; });
      std::this_thread::yield();
      sub.reset();
   }
   stop = true;
   emitter.join();

   EXPECT_GT(counter, 0);
   EXPECT_EQ(1, evt.numHandlers());
}

/// Each emission calls a permanent handler exactly once while other threads change the list;
/// run under ThreadSanitizer
TEST(EventsTest, ConcurrentEmissionsCallPermanentHandlerOnce)
{
   Event<void()> evt;
   std::atomic<int> permanentCalls { 0 };
   std::atomic<int> emissions { 0 };
   std::atomic<bool> stop { false };
   const auto permanentSub = evt.subscribe([&permanentCalls]() { ++permanentCalls; });

   const auto emit = [&evt, &emissions, &stop]() {
      while (!stop) {
         evt();
         ++emissions;
      }
   };
   const auto modify = [&evt, &emissions]() {
      // The changes must overlap with emissions, so wait until an emitter is running
      while (emissions == 0) {
         std::this_thread::yield();
      }
      for (int round = 0; round < 200; ++round) {
         std::vector<Subscription> subs;
         subs.reserve(8);
         for (int i = 0; i < 8; ++i) {
            subs.push_back(evt.subscribe([]() {}));
         }
      }
   };

   {
      JoiningThread emitter1(emit);
      JoiningThread emitter2(emit);
      {
         JoiningThread modifier1(modify);
         JoiningThread modifier2(modify);
      }
      stop = true;
   }

   EXPECT_GT(emissions, 0);
   EXPECT_EQ(emissions, permanentCalls);
   EXPECT_EQ(1, evt.numHandlers());
}

/// A handler that changes the list does not disturb the emission reading it: the change takes
/// effect with the next emission, except that a reset handler is skipped at once
TEST(EventsTest, ListChangedByHandlerLeavesRunningEmissionIntact)
{
   Event<void()> evt;
   int resetHandlerCalls = 0;
   int addedHandlerCalls = 0;
   Subscription toReset;
   std::vector<Subscription> added;
   const auto changer = evt.subscribe([&]() {
      if (added.empty()) {
         toReset.reset();
         // Enough to reallocate a list changed in place
         for (int i = 0; i < 100; ++i) {
            added.push_back(evt.subscribe([&addedHandlerCalls]() { ++addedHandlerCalls; }));
         }
      }
   });
   toReset = evt.subscribe([&resetHandlerCalls]() { ++resetHandlerCalls; });

   evt();
   EXPECT_EQ(0, resetHandlerCalls);
   EXPECT_EQ(0, addedHandlerCalls);

   evt();
   EXPECT_EQ(0, resetHandlerCalls);
   EXPECT_EQ(100, addedHandlerCalls);
   EXPECT_EQ(101, evt.numHandlers());
}

/// An event whose handlers are all gone can be emitted and subscribed to again
TEST(EventsTest, EmptiedEventStaysUsable)
{
   Event<void()> evt;
   int calls = 0;
   auto sub = evt.subscribe([&calls]() { ++calls; });

   sub.reset();
   EXPECT_EQ(0, evt.numHandlers());
   evt();
   EXPECT_EQ(0, calls);

   sub = evt.subscribe([&calls]() { ++calls; });
   evt();
   EXPECT_EQ(1, calls);
   EXPECT_EQ(1, evt.numHandlers());
}

std::atomic<int> theHookCalls { 0 };

/// Every exception a handler throws reaches the hook, although only the last is rethrown
TEST(EventsTest, ExceptionHookReceivesEveryHandlerException)
{
   theHookCalls = 0;
   const auto previous = setExceptionHook(+[](const std::exception_ptr&) { ++theHookCalls; });
   Event<void()> evt;
   const auto sub1 = evt.subscribe(+[]() { throw std::runtime_error("first"); });
   const auto sub2 = evt.subscribe(+[]() { throw 42; });   // NOLINT(bugprone-std-exception-baseclass)

   EXPECT_THROW(evt(), int);
   EXPECT_EQ(2, theHookCalls);

   setExceptionHook(previous);
}

/// A hook that throws neither replaces the handler's exception nor stops the emission
TEST(EventsTest, ThrowingExceptionHookIsContained)
{
   theHookCalls = 0;
   const auto previous = setExceptionHook(+[](const std::exception_ptr&) {
      ++theHookCalls;
      throw std::logic_error("hook failed");
   });
   Event<void(int&)> evt;
   const auto sub1 = evt.subscribe(+[](int&) { throw std::runtime_error("handler failed"); });
   const auto sub2 = evt.subscribe(&freeFunc);
   int numCalls = 0;

   EXPECT_THROW(evt(numCalls), std::runtime_error);
   EXPECT_EQ(1, theHookCalls);
   EXPECT_EQ(1, numCalls);

   setExceptionHook(previous);
}

/// The default hook names an exception not derived from std::exception as such
TEST(EventsTest, DefaultHookPrintsNonStdException)
{
   const auto previous = setExceptionHook(nullptr);
   const auto defaultHook = setExceptionHook(nullptr);

   testing::internal::CaptureStderr();
   defaultHook(std::make_exception_ptr(42));
   const auto printed = testing::internal::GetCapturedStderr();

   EXPECT_EQ("rose-events: an exception not derived from std::exception\n", printed);
   setExceptionHook(previous);
}

/// The hook learns where the handler that has thrown subscribed; the emitter gets the original exception
TEST(EventsTest, HookReportNamesHandler)
{
   static std::string report;
   report.clear();
   const auto previous = setExceptionHook(+[](const std::exception_ptr& exc) {
      try {
         std::rethrow_exception(exc);
      }
      catch (const std::exception& e) {
         report = e.what();
      }
   });
   Event<void(int&)> evt;
   const auto subscribedAt = std::source_location::current().line() + 1;
   const auto sub = evt.subscribe(+[](int&) { throw std::invalid_argument("handler failed"); });
   int value = 0;

   EXPECT_THROW(evt(value), std::invalid_argument);
   EXPECT_NE(std::string::npos, report.find(std::format("testEvents.cpp:{}", subscribedAt)));
   EXPECT_NE(std::string::npos, report.find("handler failed"));

   setExceptionHook(previous);
}

/// reset() reports a long wait for a running handler, naming it, and keeps waiting until the handler returns
TEST(EventsTest, ResetReportsLongWaitForRunningHandler)
{
   static std::atomic<bool> reported { false };
   static std::string report;
   reported = false;
   report.clear();
   const auto previousHook = setExceptionHook(+[](const std::exception_ptr& exc) {
      try {
         std::rethrow_exception(exc);
      }
      catch (const std::exception& e) {
         report = e.what();
      }
      reported = true;
   });
   const auto previousDelay = setResetReportDelay(std::chrono::milliseconds(20));

   std::atomic<bool> handlerRunning { false };
   std::atomic<bool> handlerDone { false };
   Event<void()> evt;
   const auto subscribedAt = std::source_location::current().line() + 1;
   auto sub = evt.subscribe([&handlerRunning, &handlerDone] {
      handlerRunning = true;
      // Only the report ends the handler, so reset() must report while it waits
      while (!reported) {
         std::this_thread::yield();
      }
      handlerDone = true;
   });
   std::thread emitter([&evt] { evt(); });
   while (!handlerRunning) {
      std::this_thread::yield();
   }

   sub.reset();

   EXPECT_TRUE(handlerDone);
   EXPECT_NE(std::string::npos, report.find(std::format("testEvents.cpp:{}", subscribedAt)));
   emitter.join();
   setResetReportDelay(previousDelay);
   setExceptionHook(previousHook);
}

/// A handler that returns before the delay, or a delay of zero, leads to no report
TEST(EventsTest, ResetDoesNotReportShortWaitOrWhenTurnedOff)
{
   theHookCalls = 0;
   const auto previousHook = setExceptionHook(+[](const std::exception_ptr&) { ++theHookCalls; });
   const auto previousDelay = setResetReportDelay(std::chrono::seconds(10));

   // max() means "never"; it must not overflow when compared with the elapsed time
   for (const auto delay : { std::chrono::milliseconds(10000), std::chrono::milliseconds(0),
                             std::chrono::milliseconds::max() }) {
      setResetReportDelay(delay);
      std::atomic<bool> handlerRunning { false };
      Event<void()> evt;
      auto sub = evt.subscribe([&handlerRunning] {
         handlerRunning = true;
         std::this_thread::sleep_for(std::chrono::milliseconds(20));
      });
      std::thread emitter([&evt] { evt(); });
      while (!handlerRunning) {
         std::this_thread::yield();
      }

      sub.reset();

      emitter.join();
   }
   EXPECT_EQ(0, theHookCalls);

   setResetReportDelay(previousDelay);
   setExceptionHook(previousHook);
}

/// A handler that resets its own subscription holds the lock already, so nothing waits
TEST(EventsTest, ResetFromWithinHandlerDoesNotReport)
{
   theHookCalls = 0;
   const auto previousHook = setExceptionHook(+[](const std::exception_ptr&) { ++theHookCalls; });
   const auto previousDelay = setResetReportDelay(std::chrono::milliseconds(1));
   Event<void()> evt;
   Subscription sub;
   sub = evt.subscribe([&sub] { sub.reset(); });

   evt();

   EXPECT_EQ(0, theHookCalls);
   setResetReportDelay(previousDelay);
   setExceptionHook(previousHook);
}

/// The delay defaults to 10 s, and setting it returns the delay set before
TEST(EventsTest, SetResetReportDelayReturnsPrevious)
{
   const auto first = setResetReportDelay(std::chrono::seconds(3));
   EXPECT_EQ(std::chrono::milliseconds(10000), first);
   EXPECT_EQ(std::chrono::milliseconds(3000), setResetReportDelay(first));
}

/// nullptr restores the default hook; the previous hook is returned
TEST(EventsTest, SetExceptionHookReturnsPrevious)
{
   constexpr ExceptionHook hook = +[](const std::exception_ptr&) {};
   const auto previous = setExceptionHook(hook);

   EXPECT_EQ(hook, setExceptionHook(nullptr));
   EXPECT_EQ(previous, setExceptionHook(previous));
}

TEST(EventsTest, VersionHeaderStatesOneVersion)
{
   EXPECT_EQ(std::format("{}.{}.{}", ROSE_EVENTS_VERSION_MAJOR, ROSE_EVENTS_VERSION_MINOR,
                         ROSE_EVENTS_VERSION_PATCH),
             ROSE_EVENTS_VERSION);
}

/// subscribe() takes a function, a lambda or a member function
TEST(EventsTest, SubscribeTakesCallableOrMember)
{
   struct Receiver
   {
      int calls = 0;
      void onEvent(int& counter)
      {
         ++calls;
         counter += 10;
      }
   };
   Receiver receiver;
   Event<void(int&)> evt;
   const auto functionSub = evt.subscribe(handlerInt);
   const auto lambdaSub = evt.subscribe([](int& counter) { counter += 100; });
   const auto memberSub = evt.subscribe(&receiver, &Receiver::onEvent);
   int counter = 0;

   evt(counter);

   EXPECT_EQ(111, counter);
   EXPECT_EQ(1, receiver.calls);
}

/// A Delegate's subscribe() takes them as well, and returns the handler's result
TEST(EventsTest, DelegateSubscribeTakesCallableOrMember)
{
   struct Doubler
   {
      [[nodiscard]] int twice(const int value) const { return 2 * value; }
   };
   // ReSharper disable once CppVariableCanBeMadeConstexpr
   const Doubler doubler;   // a const object takes a const member function
   Delegate<int(int)> del;

   const auto lambdaSub = del.subscribe([](const int value) { return value + 1; });
   EXPECT_EQ(3, del(2));

   const auto memberSub = del.subscribe(&doubler, &Doubler::twice);
   EXPECT_EQ(4, del(2));
}

/// subscribe() rejects an empty callable, and a report names the caller's line
TEST(EventsTest, SubscribeRejectsEmptyCallableAndReportsCallersLine)
{
   static std::string report;
   report.clear();
   const auto previous = setExceptionHook(+[](const std::exception_ptr& exc) {
      try {
         std::rethrow_exception(exc);
      }
      catch (const std::exception& e) {
         report = e.what();
      }
   });
   Event<void()> evt;
   EXPECT_THROW(static_cast<void>(evt.subscribe(std::function<void()> {})), std::logic_error);

   const auto subscribedAt = std::source_location::current().line() + 1;
   const auto sub = evt.subscribe([] { throw std::invalid_argument("handler failed"); });

   EXPECT_THROW(evt(), std::invalid_argument);
   EXPECT_NE(std::string::npos, report.find(std::format("testEvents.cpp:{}", subscribedAt)));
   setExceptionHook(previous);
}

/// Members qualified & or const& are handlers like any other
TEST(EventsTest, SubscribeTakesRefQualifiedMembers)
{
   struct Receiver
   {
      int calls = 0;
      void onEvent(int& counter) &
      {
         ++calls;
         ++counter;
      }
      void onEventConst(int& counter) const& noexcept { counter += 10; }
   };
   Receiver receiver;
   const Receiver& constReceiver = receiver;
   Event<void(int&)> evt;
   const auto sub = evt.subscribe(&receiver, &Receiver::onEvent);
   const auto constSub = evt.subscribe(&constReceiver, &Receiver::onEventConst);
   int counter = 0;

   evt(counter);

   EXPECT_EQ(11, counter);
   EXPECT_EQ(1, receiver.calls);
}

/// A parameter may take const T& for an argument T, or T for const T&: the handler sees the same value
TEST(EventsTest, HandlerTakesConstRefForValueAndValueForConstRef)
{
   struct Receiver
   {
      std::string received;
      // ReSharper disable once CppPassValueParameterByConstReference
      void onText(std::string text) { received += text; }
   };
   Receiver receiver;
   std::string seen;
   Event<void(std::string)> byValueEvent;
   const auto constRefSub = byValueEvent.subscribe([&seen](const std::string& text) { seen += text; });
   Event<void(const std::string&)> constRefEvent;
   const auto byValueSub = constRefEvent.subscribe(&receiver, &Receiver::onText);
   // ReSharper disable once CppVariableCanBeMadeConstexpr
   const std::string text = "abc";

   byValueEvent(text);
   constRefEvent(text);

   EXPECT_EQ("abc", seen);
   EXPECT_EQ("abc", receiver.received);
   EXPECT_EQ("abc", text);
}

// Overloaded free functions; one of each fits the events below
void addOne(int& counter)
{
   ++counter;
}
[[maybe_unused]] void addOne(double& counter)
{
   counter += 1.0;
}
int negate(const int value)
{
   return -value;
}
[[maybe_unused]] double negate(const double value)
{
   return -value;
}
std::size_t measure(const std::string_view prefix, const std::string& text)
{
   return prefix.size() + text.size();
}
[[maybe_unused]] std::size_t measure(const int value)
{
   return static_cast<std::size_t>(value);
}

/// An overloaded name subscribes the overload that fits the event: a free function, a member function
/// qualified & and noexcept, a member of a base class, and a const member for a const object
TEST(EventsTest, SubscribeTakesOverloadedFunctionOrMember)
{
   struct Base
   {
      void onBase(int& counter) { counter += 100; }
      void onBase(double&) {}
   };
   struct Receiver : Base
   {
      void onEvent(int& counter) & noexcept { counter += 10; }
      void onEvent(double&) {}
      void onConst(int& counter) const { counter += 1000; }
      void onConst(double&) const {}
   };
   Receiver receiver;
   const Receiver& constReceiver = receiver;
   Event<void(int&)> evt;
   const auto functionSub = evt.subscribe(addOne);
   const auto memberSub = evt.subscribe(&receiver, &Receiver::onEvent);
   const auto baseSub = evt.subscribe(&receiver, &Receiver::onBase);
   const auto constSub = evt.subscribe(&constReceiver, &Receiver::onConst);
   int counter = 0;

   evt(counter);

   EXPECT_EQ(1111, counter);
}

/// An overload fits if it takes the event's parameter types, or takes a class as const T& and any other type
/// by value; a Delegate subscribes the overload that returns its type, and returns its result
TEST(EventsTest, OverloadTakesUsualParametersAndDelegateReturnsItsResult)
{
   struct Receiver
   {
      std::string received;
      void onText(const std::string& text) { received += text; }
      void onText(int) {}
      void onNumber(const int value) { received += std::to_string(value); }
      void onNumber(const std::string&) {}
      [[nodiscard]] int twice(const int value) const { return 2 * value; }
      [[nodiscard]] double twice(const double value) const { return 2 * value; }
   };
   Receiver receiver;
   Event<void(std::string)> textEvent;
   const auto textSub = textEvent.subscribe(&receiver, &Receiver::onText);
   Event<void(const int&)> numberEvent;
   const auto numberSub = numberEvent.subscribe(&receiver, &Receiver::onNumber);
   Delegate<int(int)> doubler;
   const auto doublerSub = doubler.subscribe(&receiver, &Receiver::twice);
   Delegate<int(int)> negator;
   const auto negatorSub = negator.subscribe(negate);

   textEvent("abc");
   numberEvent(7);

   EXPECT_EQ("abc7", receiver.received);
   EXPECT_EQ(4, doubler(2));
   EXPECT_EQ(-2, negator(2));
}

/// The usual parameters take a trivially copyable type by value and any other as const T&: an overload
/// fits a mix of both, and an event of const T& takes a trivially copyable type in either form
TEST(EventsTest, OverloadTakesTriviallyCopyableTypeByValue)
{
   struct Point
   {
      int x = 0;
      int y = 0;
   };
   struct Receiver
   {
      std::string received;
      void onLabel(const std::string_view prefix, const std::string& text)
      {
         received += prefix;
         received += text;
      }
      void onLabel(int) {}
      void onPoint(const Point point) { received += std::to_string(point.x); }
      void onPoint(int) {}
      void onPointRef(const Point& point) { received += std::to_string(point.y); }
      void onPointRef(int) {}
   };
   Receiver receiver;
   Event<void(std::string_view, std::string)> labelEvent;
   const auto labelSub = labelEvent.subscribe(&receiver, &Receiver::onLabel);
   Event<void(const Point&)> pointEvent;
   const auto byValueSub = pointEvent.subscribe(&receiver, &Receiver::onPoint);
   const auto byReferenceSub = pointEvent.subscribe(&receiver, &Receiver::onPointRef);
   Delegate<std::size_t(std::string_view, std::string)> measurer;
   const auto measurerSub = measurer.subscribe(measure);

   labelEvent("a", "b");
   pointEvent(Point { 1, 2 });

   EXPECT_EQ("ab12", receiver.received);
   EXPECT_EQ(3U, measurer("ab", "c"));
}

}   // namespace

ROSE_EVENTS_DISABLE_WARNING_POP

// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Ortwin Rose
#pragma once
#include <algorithm>
#include <concepts>
#include <cstdint>
#include <functional>
#include <memory>
#include <stdexcept>
#include <type_traits>
#include <utility>
#include <variant>
// ReSharper disable once CppUnusedIncludeDirective
#include "PlatformDefs.h"   // using macros to suppress warnings across multiple compilers in uniform way

// ReSharper disable CppInconsistentNaming - we're using 'type =' to match the standard library's conventions

// ===========================================================================
// Part of the Event Framework.
// This part turns what subscribe() is given into a handler: a free function,
// a lambda or other function object, or a member function bound to an object.
// For an AsyncEvent, the handler tracks the object through the shared_ptr that
// owns it. It checks at compile time that the handler fits its event.
// ===========================================================================
namespace rose_events::inline ROSE_EVENTS_ABI_NAMESPACE
{
// Implementation details, not part of the API
namespace Internal
{
// Always false, but dependent on Ts: a static_assert on it fires only when instantiated.
// Can be replaced with 'false' from C++23 on
template <class... Ts>
inline constexpr bool DependentFalse = false;

enum class HandlerKind : uint8_t
{
   Plain,    // Free function, lambda or other function object
   Member,   // Member function bound to a raw object pointer
   Tracked   // Member function or lambda called on an object owned by a shared_ptr, while it lives
};

/// A callable, typed by the kind of handler it is; created by the factories of this part.
/// Signature is the signature of the function the user passed to subscribe(), which the
/// event checks; void if it has none or several (generic lambda). TCallable may wrap that
/// function in a lambda with another signature, so Signature cannot be derived from it.
template <HandlerKind Kind, class Signature, class TCallable>
struct [[nodiscard]] Handler
{
   // The tag keeps the copy and move constructors out of overload resolution, in which MSVC would
   // compile a lambda's conversion to a function pointer, and fail for some parameter types.
   Handler(std::in_place_t, TCallable fct) noexcept(std::is_nothrow_move_constructible_v<TCallable>)
      : callable(std::move(fct))
   {}

   // Tracked: callable calls the object through a plain pointer, valid only while a call holds receiver
   Handler(std::in_place_t, TCallable fct,
           std::weak_ptr<const void> tracked) noexcept(std::is_nothrow_move_constructible_v<TCallable>)
      : callable(std::move(fct)), receiver(std::move(tracked))
   {}

   // Rule of 6 - default construction and assignment deleted: TCallable may be a lambda, which has neither
   Handler() = delete;
   Handler(const Handler&) = default;
   Handler(Handler&&) = default;
   Handler& operator=(const Handler&) = delete;
   Handler& operator=(Handler&&) = delete;
   ~Handler() = default;

   TCallable callable;
   std::weak_ptr<const void> receiver;   // Tracked only: the object that callable calls
};

// The object a handler is bound to: a pointer to a class object, or a shared_ptr or weak_ptr holding it
template <class T>
inline constexpr bool IsObjectHandle = std::is_pointer_v<T> && std::is_class_v<std::remove_pointer_t<T>>;
template <class T>
inline constexpr bool IsObjectHandle<std::shared_ptr<T>> = true;
template <class T>
inline constexpr bool IsObjectHandle<std::weak_ptr<T>> = true;

// What subscribe(obj, fct) takes as obj
template <class T>
concept ObjectHandle = IsObjectHandle<std::remove_cvref_t<T>>;

// What subscribe(fct) takes: anything but an object, which needs a member function or lambda besides
template <class T>
concept PlainCallable = !ObjectHandle<T>;

// Class, signature and qualifiers of a member function pointer, regardless of noexcept
template <class TClass, class RetType, class TSignature, bool Const, bool RvalueOnly>
struct MemberTraitsOf
{
   using Class = TClass;
   using ReturnType = RetType;
   using Signature = TSignature;
   static constexpr bool IsConst = Const;
   static constexpr bool IsRvalueOnly = RvalueOnly;   // qualified &&: callable on a temporary only
};

template <class TMemberFct>
struct MemberTraits;
// clang-format off
template <class R, class C, class... A>
struct MemberTraits<R (C::*)(A...)> : MemberTraitsOf<C, R, R(A...), false, false> {};
template <class R, class C, class... A>
struct MemberTraits<R (C::*)(A...) const> : MemberTraitsOf<C, R, R(A...), true, false> {};
template <class R, class C, class... A>
struct MemberTraits<R (C::*)(A...) &> : MemberTraitsOf<C, R, R(A...), false, false> {};
template <class R, class C, class... A>
struct MemberTraits<R (C::*)(A...) const&> : MemberTraitsOf<C, R, R(A...), true, false> {};
template <class R, class C, class... A>
struct MemberTraits<R (C::*)(A...) &&> : MemberTraitsOf<C, R, R(A...), false, true> {};
template <class R, class C, class... A>
struct MemberTraits<R (C::*)(A...) const&&> : MemberTraitsOf<C, R, R(A...), true, true> {};
template <class R, class C, class... A>
struct MemberTraits<R (C::*)(A...) noexcept> : MemberTraitsOf<C, R, R(A...), false, false> {};
template <class R, class C, class... A>
struct MemberTraits<R (C::*)(A...) const noexcept> : MemberTraitsOf<C, R, R(A...), true, false> {};
template <class R, class C, class... A>
struct MemberTraits<R (C::*)(A...) & noexcept> : MemberTraitsOf<C, R, R(A...), false, false> {};
template <class R, class C, class... A>
struct MemberTraits<R (C::*)(A...) const& noexcept> : MemberTraitsOf<C, R, R(A...), true, false> {};
template <class R, class C, class... A>
struct MemberTraits<R (C::*)(A...) && noexcept> : MemberTraitsOf<C, R, R(A...), false, true> {};
template <class R, class C, class... A>
struct MemberTraits<R (C::*)(A...) const&& noexcept> : MemberTraitsOf<C, R, R(A...), true, true> {};
// clang-format on

// Requires that TCallable has exactly one, non-template operator() whose address can be taken.
template <class TCallable>
concept HasSingleCallOperator = requires { &TCallable::operator(); };

// Signature of a function object with exactly one call operator; void otherwise
template <class TCallable>
struct CallSignature
{
   using type = void;
};

// An operator() qualified && cannot be called on the stored object:
// without a signature, the check rejects it
template <class TCallable>
   requires HasSingleCallOperator<TCallable>
struct CallSignature<TCallable>
{
   using Traits = MemberTraits<decltype(&TCallable::operator())>;
   using type = std::conditional_t<Traits::IsRvalueOnly, void, typename Traits::Signature>;
};

template <class TCallable>
using SignatureOf = CallSignature<TCallable>::type;

// A value or const reference type: a handler cannot write back through it
template <class T>
concept ReadOnly = !std::is_reference_v<T> || std::is_const_v<std::remove_reference_t<T>>;

// A parameter takes the argument if their types are the same, or are T and const T& in either order.
// T for const T& copies: as for any by-value parameter, the copy constructor must not be explicit.
template <class Arg, class Param>
inline constexpr bool ParamFits =
   std::is_same_v<Arg, Param> || (ReadOnly<Arg> && ReadOnly<Param> &&
                                  std::is_same_v<std::remove_cvref_t<Arg>, std::remove_cvref_t<Param>> &&
                                  std::is_convertible_v<Arg, Param>);

template <class Expected, class Signature>
inline constexpr bool ParamsFit = false;
template <class RetType, class... Args, class... Params>
   requires(sizeof...(Args) == sizeof...(Params))
inline constexpr bool ParamsFit<RetType(Args...), RetType(Params...)> = (ParamFits<Args, Params> && ...);

template <class Signature>
struct SignatureParts;
template <class RetType, class... Params>
struct SignatureParts<RetType(Params...)>
{
   using ReturnType = RetType;
   using ParamsOnly = void(Params...);
};

// Result of calling TCallable with Args; a wrapper that returns void for its callable specializes it
template <class TCallable, class... Args>
struct CallResult : std::invoke_result<TCallable&, Args...>
{};

// Return type of handler called with Args: from its signature, or from the call (generic lambda)
template <class Signature, class TCallable, class... Args>
consteval auto resultOf() noexcept
{
   if constexpr (!std::is_void_v<Signature>) {
      return std::type_identity<typename SignatureParts<Signature>::ReturnType> {};
   }
   else if constexpr (std::is_invocable_v<TCallable&, Args...>) {
      return std::type_identity<typename CallResult<TCallable, Args...>::type> {};
   }
   else {
      return std::type_identity<void> {};   // not callable at all, which is reported as such
   }
}

template <class Signature, class TCallable, class RetType, class... Args>
consteval bool checkHandlerOf(std::type_identity<RetType(Args...)>) noexcept
{
   constexpr bool copyable = std::is_copy_constructible_v<TCallable>;
   static_assert(copyable, "A handler must be copyable, as the event stores it in a std::function");

   // A generic lambda has no signature: it must be callable with the event's arguments
   constexpr bool takesArgs = [] {
      if constexpr (std::is_void_v<Signature>) {
         return std::is_invocable_v<TCallable&, Args...>;
      }
      else {
         return ParamsFit<void(Args...), typename SignatureParts<Signature>::ParamsOnly>;
      }
   }();

   static_assert(takesArgs, "The handler's parameter types must be those of the event "
                            "(a parameter may take const T& for T, or T for const T&)");

   using Result = decltype(resultOf<Signature, TCallable, Args...>())::type;
   constexpr bool returnsVoid = !takesArgs || !std::is_void_v<RetType> || std::is_void_v<Result>;
   static_assert(returnsVoid, "A handler must return void, as the event returns no value");

   constexpr bool returnFits = !takesArgs || std::is_void_v<RetType> || std::is_same_v<Result, RetType>;
   static_assert(returnFits, "The handler's return type must be that of the Delegate");

   return copyable && takesArgs && returnsVoid && returnFits;
}

/// Rejects at compile time a handler that does not fit an event of signature Expected.
/// Returns whether it fits, so that the caller can stop before errors that would follow.
template <class Expected, class Signature, class TCallable>
consteval bool checkHandler() noexcept
{
   return checkHandlerOf<Signature, TCallable>(std::type_identity<Expected> {});
}

// Handler calling fct on obj; throws std::logic_error if obj or fct is null
template <class TInstance, class Fct, class RetType, class... Args>
auto makeMemberHandler(TInstance* obj, Fct fct, std::type_identity<RetType(Args...)>)
{
   ROSE_EVENTS_SUPPRESS_WARNINGNR(26477)   // strange warning: Use 'nullptr' rather than 0 or NULL
   if (obj == nullptr || fct == nullptr) [[unlikely]] {
      throw std::logic_error("subscribe() requires both object and member function to be defined");
   }

   // The event's argument types may differ from the parameters Args (T versus const T&)
   auto call = [obj, fct]<class... EventArgs>(EventArgs&&... args) -> RetType {
      return std::invoke(fct, obj, std::forward<EventArgs>(args)...);
   };
   return Handler<HandlerKind::Member, RetType(Args...), decltype(call)>(std::in_place, std::move(call));
}

// The object that a tracked handler calls; an object not (yet) owned by a shared_ptr would never be called
template <class TInstance>
TInstance* requireOwned(const std::weak_ptr<TInstance>& obj)
{
   const auto owner = obj.lock();
   if (!owner) [[unlikely]] {
      throw std::logic_error("Tracked handler requires an object owned by a shared_ptr");
   }
   return owner.get();
}

// Handler calling fct on obj. The event keeps obj alive during each call, and skips the call once obj is
// gone. Throws std::logic_error if no shared_ptr owns obj, or fct is null.
template <class TInstance, class Fct, class... Args>
auto makeTrackedHandler(std::weak_ptr<TInstance> obj, Fct fct, std::type_identity<void(Args...)>)
{
   TInstance* const self = requireOwned(obj);
   ROSE_EVENTS_SUPPRESS_WARNINGNR(26477)   // strange warning: Use 'nullptr' rather than 0 or NULL
   if (fct == nullptr) [[unlikely]] {
      throw std::logic_error("subscribe() requires a member function, not nullptr");
   }

   // Informational (/Wall): MSVC packs this lambda's captures tighter than older versions did
   ROSE_EVENTS_SUPPRESS_WARNINGNR(4371)
   auto call = [self, fct]<class... EventArgs>(EventArgs&&... args) {
      std::invoke(fct, self, std::forward<EventArgs>(args)...);
   };
   return Handler<HandlerKind::Tracked, void(Args...), decltype(call)>(std::in_place, std::move(call),
                                                                       std::move(obj));
}

// Handler calling lambda(*obj, args...), kept alive by the event as for makeTrackedHandler; Signature is
// the lambda's own, whose first parameter is the object
template <class TInstance, class TCallable, class RetType, class Self, class... Args>
auto makeTrackedLambda(std::weak_ptr<TInstance> obj, TCallable fct,
                       std::type_identity<RetType(Self, Args...)>)
{
   constexpr bool takesObject =
      std::is_lvalue_reference_v<Self> && std::is_convertible_v<TInstance*, std::remove_reference_t<Self>*>;
   static_assert(takesObject,
                 "A tracked lambda takes the object as its first parameter: [](Class& self, ...)");
   static_assert(std::is_void_v<RetType>, "A tracked handler must return void");

   if constexpr (takesObject) {
      TInstance* const self = requireOwned(obj);
      auto call = [self, fct = std::move(fct)]<class... EventArgs>(EventArgs&&... args) mutable {
         std::invoke(fct, *self, std::forward<EventArgs>(args)...);
      };
      return Handler<HandlerKind::Tracked, void(Args...), decltype(call)>(std::in_place, std::move(call),
                                                                          std::move(obj));
   }
}

// Calls fct(*obj, args...) for a generic lambda, kept alive by the event as for makeTrackedHandler.
// A class rather than a lambda, so that CallResult shows the event's check what fct returns.
template <class TInstance, class TCallable>
struct TrackedGenericCall
{
   TInstance* obj;
   TCallable fct;

   template <class... Args>
      requires std::invocable<TCallable&, TInstance&, Args...>
   void operator()(Args&&... args)
   {
      std::invoke(fct, *obj, std::forward<Args>(args)...);
   }
};

template <class TInstance, class TCallable, class... Args>
struct CallResult<TrackedGenericCall<TInstance, TCallable>, Args...>
   : std::invoke_result<TCallable&, TInstance&, Args...>
{};

// Generic lambda: fits an event whose arguments it accepts after the object
template <class TInstance, class TCallable>
auto makeTrackedLambda(std::weak_ptr<TInstance> obj, TCallable fct, std::type_identity<void>)
{
   TInstance* const self = requireOwned(obj);
   using Call = TrackedGenericCall<TInstance, TCallable>;
   return Handler<HandlerKind::Tracked, void, Call>(std::in_place, Call { self, std::move(fct) },
                                                    std::move(obj));
}

// Lambda without parameters: no object to call on
template <class TInstance, class TCallable, class Signature>
auto makeTrackedLambda(std::weak_ptr<TInstance>, TCallable, std::type_identity<Signature>)
{
   static_assert(DependentFalse<Signature>,
                 "A tracked lambda takes the object as its first parameter: [](Class& self, ...)");
}

template <class TInstance>
concept SharesFromThis = requires(TInstance* obj) { obj->weak_from_this(); };

// Tracks obj through the shared_ptr owning it, whichever class names enable_shared_from_this.
// Throws std::logic_error if obj is null or no shared_ptr owns it yet, as in its constructor.
template <class TInstance>
std::weak_ptr<TInstance> weakFromThis(TInstance* obj)
{
   if constexpr (!SharesFromThis<TInstance>) {
      static_assert(SharesFromThis<TInstance>, "AsyncEvent::subscribe(obj, ...) requires a shared_ptr "
                                               "or weak_ptr, or a class derived publicly from "
                                               "std::enable_shared_from_this");
      return {};
   }
   else {
      const auto owner = obj ? obj->weak_from_this().lock() : nullptr;
      if (!owner) [[unlikely]] {
         throw std::logic_error("AsyncEvent::subscribe(obj, ...) requires an object owned by a shared_ptr; "
                                "it cannot subscribe from a constructor");
      }
      // Aliasing: points to obj, shares the owner's reference count
      return std::shared_ptr<TInstance>(owner, obj);
   }
}

// ---------------------------------------------------------------------------
// Factories of handlers, which subscribe() calls with what it is given
// ---------------------------------------------------------------------------

/// Free function; throws std::logic_error if fct is null
template <typename RetType, typename... Args>
auto makeHandler(RetType (*fct)(Args...))
{
   if (!fct) [[unlikely]] {
      throw std::logic_error("subscribe() requires a function, not nullptr");
   }
   return Handler<HandlerKind::Plain, RetType(Args...), RetType (*)(Args...)>(std::in_place, fct);
}

/// Lambda or other function object; may be mutable or generic.
/// Throws std::logic_error for an empty one, e.g. an empty std::function.
template <typename TCallable>
   requires std::is_class_v<std::remove_cvref_t<TCallable>>
auto makeHandler(TCallable&& callable)
{
   using Callable = std::remove_cvref_t<TCallable>;

   // A class without state, such as a lambda without captures, cannot be empty.
   // Not asked through its conversion to a function pointer, which MSVC would compile.
   if constexpr (!std::is_empty_v<Callable>) {
      if constexpr (requires(const Callable& c) {
                       { c == nullptr } -> std::convertible_to<bool>;
                    }) {
         if (callable == nullptr) [[unlikely]] {
            throw std::logic_error("subscribe() requires a callable, not an empty one");
         }
      }
   }
   return Handler<HandlerKind::Plain, SignatureOf<Callable>, Callable>(std::in_place,
                                                                       std::forward<TCallable>(callable));
}

/// Rejects at compile time a member function that cannot be called on an object of TInstance.
/// Returns whether it can, so that the caller can stop before errors that would follow.
template <class TInstance, class TFct>
consteval bool checkMember() noexcept
{
   using Traits = MemberTraits<TFct>;
   constexpr bool onLvalue = !Traits::IsRvalueOnly;
   static_assert(onLvalue, "A member function qualified && cannot be a handler");

   constexpr bool constFits = Traits::IsConst || !std::is_const_v<TInstance>;
   static_assert(constFits, "A const object requires a const member function");

   constexpr bool convertible = std::is_convertible_v<TInstance*, const typename Traits::Class*>;
   static_assert(convertible, "Class of object must be convertible to class of method");

   return onLvalue && constFits && convertible;
}

// -------------------------------------------------------------------------
// Member function bound to obj, for a Delegate or Event; an AsyncEvent tracks obj instead
// (makeAsyncHandler). A const obj takes a const member function only.
// The handler stays bound to obj: if obj holds its Subscription, obj must delete its move operations.
// Throws std::logic_error if obj or fct is null.
template <class TInstance, class TFct>
   requires std::is_member_function_pointer_v<TFct>
auto makeHandler(TInstance* obj, TFct fct)
{
   if constexpr (checkMember<TInstance, TFct>()) {
      using Signature = MemberTraits<TFct>::Signature;
      return makeMemberHandler(obj, fct, std::type_identity<Signature> {});
   }
}

// -------------------------------------------------------------------------
// Member function of an object owned by a shared_ptr,
// e.g. weak_from_this(); a const object takes a const member function only.
// Each call keeps the object alive; once it is destroyed, the call is skipped.
// Only an AsyncEvent accepts it; throws std::logic_error if obj has expired or fct is null.
template <class TInstance, class TFct>
   requires std::is_member_function_pointer_v<TFct>
auto makeHandler(std::weak_ptr<TInstance> obj, TFct fct)
{
   using Traits = MemberTraits<TFct>;
   constexpr bool returnsVoid = std::is_void_v<typename Traits::ReturnType>;
   static_assert(returnsVoid, "A tracked handler must return void");
   if constexpr (checkMember<TInstance, TFct>() && returnsVoid) {
      return makeTrackedHandler(std::move(obj), fct, std::type_identity<typename Traits::Signature> {});
   }
}

/// Lambda called as fct(*obj, args...) while obj is alive; it takes the object as its first
/// parameter, so it need not capture it. Only an AsyncEvent accepts it; throws std::logic_error
/// if obj has expired.
template <class TInstance, typename TCallable>
   requires std::is_class_v<std::remove_cvref_t<TCallable>>
auto makeHandler(std::weak_ptr<TInstance> obj, TCallable&& fct)
{
   using Callable = std::remove_cvref_t<TCallable>;
   return makeTrackedLambda(std::move(obj), Callable(std::forward<TCallable>(fct)),
                            std::type_identity<SignatureOf<Callable>> {});
}

// -------------------------------------------------------------------------
// Handlers for an AsyncEvent on an object whose class derives from std::enable_shared_from_this,
// as for subscribe(this, &Class::method) or subscribe(this, [](Class& self, ...) {...}).
// Each call keeps the object alive; once it is destroyed, the call is skipped.
// Throw std::logic_error if no shared_ptr owns obj yet, as in its constructor, or fct is null.
template <class TInstance, class TFct>
   requires std::is_member_function_pointer_v<TFct>
auto makeAsyncHandler(TInstance* obj, TFct fct)
{
   return makeHandler(weakFromThis(obj), fct);
}

template <class TInstance, typename TCallable>
   requires std::is_class_v<std::remove_cvref_t<TCallable>>
auto makeAsyncHandler(TInstance* obj, TCallable&& fct)
{
   return makeHandler(weakFromThis(obj), std::forward<TCallable>(fct));
}

// -------------------------------------------------------------------------
// The same for an object held by a shared_ptr or weak_ptr, from outside its class; its class
// need not derive from std::enable_shared_from_this.
// Throw std::logic_error if no object is held any more, or fct is null.
template <class TInstance, typename TFct>
auto makeAsyncHandler(const std::shared_ptr<TInstance>& obj, TFct&& fct)
{
   return makeHandler(std::weak_ptr<TInstance>(obj), std::forward<TFct>(fct));
}

template <class TInstance, typename TFct>
auto makeAsyncHandler(std::weak_ptr<TInstance> obj, TFct&& fct)
{
   return makeHandler(std::move(obj), std::forward<TFct>(fct));
}

// Handler of subscribe(obj, fct) of a Delegate or Event: bound to a plain pointer,
// or tracked through a shared_ptr or weak_ptr, which these events reject
template <class TObject, class TFct>
auto makeBoundHandler(TObject&& obj, TFct&& fct)
{
   if constexpr (std::is_pointer_v<std::remove_cvref_t<TObject>>) {
      return makeHandler(std::forward<TObject>(obj), std::forward<TFct>(fct));
   }
   else {
      return makeAsyncHandler(std::forward<TObject>(obj), std::forward<TFct>(fct));
   }
}

// ---------------------------------------------------------------------------
// Overloaded names. A template cannot deduce a type from an overloaded name,
// so subscribe() takes it as one of the types below instead: each constructor
// takes one form of function that fits the event, and overload resolution
// picks the overload that fits.
// A compiler error about one of them means that no overload fits, or that several fit equally.
// ---------------------------------------------------------------------------

// How a parameter usually takes an argument of type T: a trivially copyable type by value, any other as
// const T&. A writable reference stays as it is.
template <class T>
using UsualParam =
   std::conditional_t<std::is_reference_v<T> && !std::is_const_v<std::remove_reference_t<T>>, T,
                      std::conditional_t<std::is_trivially_copyable_v<std::remove_cvref_t<T>>,
                                         std::remove_cvref_t<T>, const std::remove_cvref_t<T>&>>;

// Whether the usual parameters are another list than the event's own
template <class... Args>
inline constexpr bool UsualParamsDiffer = !std::is_same_v<void(Args...), void(UsualParam<Args>...)>;

/// A free or static member function that fits an event of Signature, picked from an overloaded name.
/// Noexcept functions fit as well, through the conversion to a function that may throw.
template <class Signature>
struct FittingFunctionOf;
template <class RetType, class... Args>
struct FittingFunctionOf<RetType(Args...)>
{
   using Exact = RetType (*)(Args...);
   using Usual = RetType (*)(UsualParam<Args>...);

   // Implicit conversion is what makes a subscription to an overloaded name work
   // ReSharper disable CppNonExplicitConvertingConstructor
   FittingFunctionOf(Exact fct) noexcept : overload(std::in_place_index<0>, fct) {}

   FittingFunctionOf(Usual fct) noexcept
      requires UsualParamsDiffer<Args...>
      : overload(std::in_place_index<1>, fct)
   {}
   // ReSharper restore CppNonExplicitConvertingConstructor

   std::variant<Exact, Usual> overload;
};

// The forms of a member function of TClass that a handler may take
template <class TClass, class RetType, class... Params>
struct MemberForms
{
   using Const = RetType (TClass::*)(Params...) const;
   using ConstRef = RetType (TClass::*)(Params...) const&;
   using Mutable = RetType (TClass::*)(Params...);
   using Ref = RetType (TClass::*)(Params...) &;
};

/// A member function that fits an event of Signature and can be called on an object of TInstance,
/// picked from an overloaded name; a const TInstance takes a const member function only.
/// A member function of a base class fits through the conversion to a member of TInstance.
template <class TInstance, class Signature>
struct FittingMemberOf;
template <class TInstance, class RetType, class... Args>
struct FittingMemberOf<TInstance, RetType(Args...)>
{
   using Exact = MemberForms<std::remove_const_t<TInstance>, RetType, Args...>;
   using Usual = MemberForms<std::remove_const_t<TInstance>, RetType, UsualParam<Args>...>;
   static constexpr bool Mutable = !std::is_const_v<TInstance>;
   static constexpr bool Differs = UsualParamsDiffer<Args...>;

   // The const forms come first, so that both alternatives give them the same index
   using ConstOverload = std::variant<typename Exact::Const, typename Exact::ConstRef, typename Usual::Const,
                                      typename Usual::ConstRef>;
   using AnyOverload = std::variant<typename Exact::Const, typename Exact::ConstRef, typename Usual::Const,
                                    typename Usual::ConstRef, typename Exact::Mutable, typename Exact::Ref,
                                    typename Usual::Mutable, typename Usual::Ref>;

   // Implicit conversion is what makes a subscription to an overloaded name work
   // ReSharper disable CppNonExplicitConvertingConstructor
   FittingMemberOf(Exact::Const fct) noexcept : overload(std::in_place_index<0>, fct) {}
   FittingMemberOf(Exact::ConstRef fct) noexcept : overload(std::in_place_index<1>, fct) {}
   FittingMemberOf(Usual::Const fct) noexcept
      requires Differs
      : overload(std::in_place_index<2>, fct)
   {}
   FittingMemberOf(Usual::ConstRef fct) noexcept
      requires Differs
      : overload(std::in_place_index<3>, fct)
   {}
   FittingMemberOf(Exact::Mutable fct) noexcept
      requires Mutable
      : overload(std::in_place_index<4>, fct)
   {}
   FittingMemberOf(Exact::Ref fct) noexcept
      requires Mutable
      : overload(std::in_place_index<5>, fct)
   {}
   FittingMemberOf(Usual::Mutable fct) noexcept
      requires(Mutable && Differs)
      : overload(std::in_place_index<6>, fct)
   {}
   FittingMemberOf(Usual::Ref fct) noexcept
      requires(Mutable && Differs)
      : overload(std::in_place_index<7>, fct)
   {}
   // ReSharper restore CppNonExplicitConvertingConstructor

   std::conditional_t<Mutable, AnyOverload, ConstOverload> overload;
};

// Class of the object that an ObjectHandle refers to
template <class T>
struct ObjectClassOf;
template <class T>
struct ObjectClassOf<T*>
{
   using type = T;
};
template <class T>
struct ObjectClassOf<std::shared_ptr<T>>
{
   using type = T;
};
template <class T>
struct ObjectClassOf<std::weak_ptr<T>>
{
   using type = T;
};

// Not deducible: subscribe() deduces TObject from the object alone
template <class TObject>
using ObjectClass = ObjectClassOf<std::remove_cvref_t<TObject>>::type;

// What subscribe() takes as an overloaded name: TFct defaults to the Fitting type, which only an
// overloaded name leaves undeduced. Any other argument fails the constraint and is never converted to
// the Fitting type: MSVC would compile a lambda's conversion to a function pointer for that, which fails
// for a parameter with an explicit copy constructor.
template <class TFct, class Signature>
concept OverloadedFunction = std::same_as<TFct, FittingFunctionOf<Signature>>;

template <class TFct, class TObject, class Signature>
concept OverloadedMember = std::same_as<TFct, FittingMemberOf<ObjectClass<TObject>, Signature>>;
}   // namespace Internal
}   // namespace rose_events::inline ROSE_EVENTS_ABI_NAMESPACE

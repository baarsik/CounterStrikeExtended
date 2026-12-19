# Warnings that inherited GoldSrc sources still raise under Clang. They stay reported without failing a
# build that turns warnings into errors. This list lives apart from RuntimeTargets.cmake because source
# manifests include it directly: some component fixtures include them without the runtime helpers.
set(CSE_CLANG_NONFATAL_WARNINGS
  -Wno-error=unused-parameter
  -Wno-error=unknown-pragmas
  -Wno-error=writable-strings
  -Wno-error=overloaded-virtual
  -Wno-error=deprecated-copy-with-user-provided-copy
  -Wno-error=deprecated-declarations
  -Wno-error=missing-field-initializers
  -Wno-error=sign-compare
  -Wno-error=switch
  -Wno-error=invalid-offsetof
  -Wno-error=missing-braces
  -Wno-error=inconsistent-missing-override
  -Wno-error=nontrivial-memcall
  -Wno-error=null-arithmetic
  -Wno-error=null-conversion
  -Wno-error=logical-op-parentheses
  -Wno-error=pointer-bool-conversion
  -Wno-error=tautological-pointer-compare
  -Wno-error=unused-value
  -Wno-error=unused-but-set-variable
  -Wno-error=unused-private-field
  -Wno-error=delete-non-abstract-non-virtual-dtor
  -Wno-error=delete-abstract-non-virtual-dtor)

//share animation scratch storage between mutually exclusive game views.
#include "animation_memory.h"
AnimationMemory animation_memory;
static unsigned current_owner;
bool animation_claim(unsigned owner){bool changed=current_owner!=owner;current_owner=owner;return changed;}
bool animation_owned_by(unsigned owner){return current_owner==owner;}

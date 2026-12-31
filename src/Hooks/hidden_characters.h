#pragma once

namespace band3 {

// Whether the session musicians are only picked from the regular characters
// (content::IsRegularCharacter). Those in the slots now are picked again if they
// aren't. Any thread.
void PickRegularCharacters(bool only);

}

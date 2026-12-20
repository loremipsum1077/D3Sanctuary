#pragma once
#include "X/Sigma/DataStructures/DataArraysTemplated.h"
#include "X/Common/Attributes/FastAttribute.h"
#include <optional>

void initialize_attributes();
void dispose_attributes();
void FastAttribGroupApplyDirty(AttribGroupID);
bool valid_integer_key(Attrib, int);
std::optional<int> published_integer(AttribGroupID, FastAttribKey);
bool writable_stat(Attrib index);
std::optional<float> published_stat(AttribGroupID group, Attrib index);
float published_pool(AttribGroupID group, FastAttribKey key);

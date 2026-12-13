// TODO(M5): every test here fails until the stubs in json/schema.cpp are
// implemented.  Expected values follow Pi v1.5.0's
// schema/src/{coerce,explain}.ts (pi-schema), restricted to the subset
// documented in json/schema.h.

#include <json/schema.h>

#include <string>

#include <gtest/gtest.h>

#include <json/parse.h>
#include <json/write.h>
#include <util/aliases.h>

using namespace pi::json;

namespace {
Value js(strv text) {
    auto v = parse(text);
    EXPECT_TRUE(v.has_value()) << "bad JSON in test: " << text;
    return v ? *v : Value{};
}

// Compact JSON of coerce(schema, value).
str co(strv schema, strv value) {
    return to_json(coerce(js(schema), js(value)));
}

vec<SchemaError> errs(strv schema, strv value) {
    return validate(js(schema), js(value));
}

SchemaError E(str path, str keyword, str message) {
    return SchemaError{s::move(path), s::move(keyword), s::move(message)};
}
}  // namespace

// ===========================================================================
// validate: type
// ===========================================================================

TEST(SchemaValidate, EmptySchemaAcceptsAnything) {
    for (strv v : {"null", "1", "2.5", R"("s")", "true", "[]", "{}"})
        EXPECT_TRUE(errs("{}", v).empty()) << v;
}

TEST(SchemaValidate, EachTypeAcceptsItsValues) {
    EXPECT_TRUE(errs(R"({"type":"string"})", R"("x")").empty());
    EXPECT_TRUE(errs(R"({"type":"integer"})", "3").empty());
    EXPECT_TRUE(errs(R"({"type":"number"})", "3.5").empty());
    EXPECT_TRUE(errs(R"({"type":"boolean"})", "false").empty());
    EXPECT_TRUE(errs(R"({"type":"null"})", "null").empty());
    EXPECT_TRUE(errs(R"({"type":"array"})", "[1]").empty());
    EXPECT_TRUE(errs(R"({"type":"object"})", R"({"a":1})").empty());
}

TEST(SchemaValidate, IntegerSatisfiesNumber) {
    EXPECT_TRUE(errs(R"({"type":"number"})", "3").empty());
}

TEST(SchemaValidate, IntegralDoubleIsAnInteger) {
    EXPECT_TRUE(errs(R"({"type":"integer"})", "3.0").empty());
}

TEST(SchemaValidate, TypeMismatchMessage) {
    EXPECT_EQ(errs(R"({"type":"string"})", "5"),
              (vec<SchemaError>{E("", "type", "expected string, got integer")}));
    EXPECT_EQ(errs(R"({"type":"integer"})", "2.5"),
              (vec<SchemaError>{E("", "type", "expected integer, got number")}));
}

TEST(SchemaValidate, ActualTypeNames) {
    struct Case { strv value; strv got; };
    for (Case c : {Case{"null", "null"}, Case{"[1]", "array"}, Case{"7", "integer"}, Case{"7.5", "number"},
                   Case{R"("s")", "string"}, Case{"true", "boolean"}, Case{"{}", "object"}}) {
        vec<SchemaError> e = errs(R"({"type":"none-of-these"})", c.value);
        // An unknown type name matches nothing; the message still names the actual type.
        ASSERT_EQ(e.size(), 1u) << c.value;
        EXPECT_EQ(e[0].message, "expected none-of-these, got " + str(c.got)) << c.value;
    }
}

TEST(SchemaValidate, TypeArrayMessageJoinsWithOr) {
    EXPECT_EQ(errs(R"({"type":["integer","null"]})", R"("x")"),
              (vec<SchemaError>{E("", "type", "expected integer or null, got string")}));
    EXPECT_TRUE(errs(R"({"type":["integer","null"]})", "null").empty());
}

TEST(SchemaValidate, WrongTypeReportsOnlyTheTypeError) {
    // required / properties are not checked under a value of the wrong type.
    EXPECT_EQ(errs(R"({"type":"object","required":["a"],"minimum":3})", "[1]"),
              (vec<SchemaError>{E("", "type", "expected object, got array")}));
}

// ===========================================================================
// validate: object keywords
// ===========================================================================

TEST(SchemaValidate, RequiredIsMissingAtTheMemberPath) {
    EXPECT_EQ(errs(R"({"type":"object","required":["path"]})", "{}"),
              (vec<SchemaError>{E("/path", "required", "missing")}));
}

TEST(SchemaValidate, EveryMissingRequiredInSchemaOrder) {
    EXPECT_EQ(errs(R"({"type":"object","required":["b","a"]})", "{}"),
              (vec<SchemaError>{E("/b", "required", "missing"), E("/a", "required", "missing")}));
}

TEST(SchemaValidate, PropertiesAreCheckedWhenPresent) {
    strv schema = R"({"type":"object","properties":{"a":{"type":"string"},"b":{"type":"integer"}}})";
    EXPECT_TRUE(errs(schema, "{}").empty());
    EXPECT_TRUE(errs(schema, R"({"a":"x","b":1,"extra":true})").empty()) << "extra keys allowed by default";
    EXPECT_EQ(errs(schema, R"({"a":1})"), (vec<SchemaError>{E("/a", "type", "expected string, got integer")}));
}

TEST(SchemaValidate, AdditionalPropertiesFalse) {
    strv schema = R"({"type":"object","properties":{"a":{}},"additionalProperties":false})";
    EXPECT_TRUE(errs(schema, R"({"a":1})").empty());
    EXPECT_EQ(errs(schema, R"({"a":1,"x":2,"y":3})"),
              (vec<SchemaError>{E("/x", "additionalProperties", "unknown field"),
                                E("/y", "additionalProperties", "unknown field")}));
}

TEST(SchemaValidate, AdditionalPropertiesSchema) {
    strv schema = R"({"type":"object","properties":{"a":{}},"additionalProperties":{"type":"string"}})";
    EXPECT_TRUE(errs(schema, R"({"a":1,"x":"ok"})").empty());
    EXPECT_EQ(errs(schema, R"({"x":true})"), (vec<SchemaError>{E("/x", "type", "expected string, got boolean")}));
}

TEST(SchemaValidate, ErrorOrderRequiredThenPropertiesInSchemaOrderThenAdditional) {
    strv schema = R"({"type":"object","required":["z"],
        "properties":{"a":{"type":"string"},"b":{"type":"integer"},"z":{}},
        "additionalProperties":false})";
    EXPECT_EQ(errs(schema, R"({"q":1,"b":"x","a":1})"),
              (vec<SchemaError>{
                  E("/z", "required", "missing"),
                  E("/a", "type", "expected string, got integer"),
                  E("/b", "type", "expected integer, got string"),
                  E("/q", "additionalProperties", "unknown field"),
              }));
}

// ===========================================================================
// validate: arrays, enum, const, minimum / maximum
// ===========================================================================

TEST(SchemaValidate, ItemsAreCheckedWithIndexPaths) {
    EXPECT_EQ(errs(R"({"type":"array","items":{"type":"string"}})", R"(["a",2,"c",false])"),
              (vec<SchemaError>{E("/1", "type", "expected string, got integer"),
                                E("/3", "type", "expected string, got boolean")}));
}

TEST(SchemaValidate, Enum) {
    strv schema = R"({"type":"string","enum":["lines","bytes"]})";
    EXPECT_TRUE(errs(schema, R"("lines")").empty());
    EXPECT_EQ(errs(schema, R"("chars")"), (vec<SchemaError>{E("", "enum", R"(expected one of ["lines","bytes"])")}));
}

TEST(SchemaValidate, EnumOfMixedValues) {
    strv schema = R"({"enum":[1,"a",null]})";
    EXPECT_TRUE(errs(schema, "null").empty());
    EXPECT_EQ(errs(schema, "2"), (vec<SchemaError>{E("", "enum", R"(expected one of [1,"a",null])")}));
}

TEST(SchemaValidate, Const) {
    EXPECT_TRUE(errs(R"({"const":"x"})", R"("x")").empty());
    EXPECT_EQ(errs(R"({"const":"x"})", R"("y")"), (vec<SchemaError>{E("", "const", R"(expected "x")")}));
}

TEST(SchemaValidate, MinimumAndMaximum) {
    strv schema = R"({"type":"integer","minimum":1,"maximum":10})";
    EXPECT_TRUE(errs(schema, "1").empty());
    EXPECT_TRUE(errs(schema, "10").empty());
    EXPECT_EQ(errs(schema, "0"), (vec<SchemaError>{E("", "minimum", "expected >= 1")}));
    EXPECT_EQ(errs(schema, "11"), (vec<SchemaError>{E("", "maximum", "expected <= 10")}));
}

TEST(SchemaValidate, FractionalMinimum) {
    EXPECT_EQ(errs(R"({"type":"number","minimum":0.5})", "0.25"),
              (vec<SchemaError>{E("", "minimum", "expected >= 0.5")}));
}

TEST(SchemaValidate, UnknownKeywordsAreIgnored) {
    EXPECT_TRUE(errs(R"({"type":"string","x-custom":42,"description":"d"})", R"("v")").empty());
}

// ===========================================================================
// validate: anyOf / oneOf
// ===========================================================================

TEST(SchemaValidate, AnyOfPassesWhenABranchMatches) {
    strv schema = R"({"anyOf":[{"type":"string"},{"type":"integer"}]})";
    EXPECT_TRUE(errs(schema, R"("a")").empty());
    EXPECT_TRUE(errs(schema, "1").empty());
}

TEST(SchemaValidate, AnyOfWithNoMatchingBranch) {
    EXPECT_EQ(errs(R"({"anyOf":[{"type":"string"},{"type":"integer"}]})", "true"),
              (vec<SchemaError>{E("", "anyOf", "matches no alternative")}));
}

TEST(SchemaValidate, OneOfWithNoMatchingBranch) {
    EXPECT_EQ(errs(R"({"oneOf":[{"type":"string"},{"type":"integer"}]})", "[]"),
              (vec<SchemaError>{E("", "oneOf", "matches no alternative")}));
}

// ===========================================================================
// validate: nested paths and JSON Pointer escaping
// ===========================================================================

TEST(SchemaValidate, NestedPath) {
    strv schema = R"({"type":"object","properties":{"edits":{"type":"array","items":{
        "type":"object","required":["oldText"],"properties":{"oldText":{"type":"string"}}}}}})";
    EXPECT_EQ(errs(schema, R"({"edits":[{"oldText":"a"},{"oldText":5},{}]})"),
              (vec<SchemaError>{E("/edits/1/oldText", "type", "expected string, got integer"),
                                E("/edits/2/oldText", "required", "missing")}));
}

TEST(SchemaValidate, PointerEscapesSlashAndTilde) {
    strv schema = R"({"type":"object","required":["a/b","c~d"]})";
    EXPECT_EQ(errs(schema, "{}"),
              (vec<SchemaError>{E("/a~1b", "required", "missing"), E("/c~0d", "required", "missing")}));
}

// ===========================================================================
// coerce: pass 1, optional nulls
// ===========================================================================

TEST(SchemaCoerce, OptionalNullIsDropped) {
    EXPECT_EQ(co(R"({"type":"object","properties":{"offset":{"type":"number"}}})", R"({"offset":null,"p":1})"),
              R"({"p":1})");
}

TEST(SchemaCoerce, OptionalNullAllowedBySchemaStays) {
    EXPECT_EQ(co(R"({"type":"object","properties":{"a":{"type":["string","null"]}}})", R"({"a":null})"),
              R"({"a":null})");
}

TEST(SchemaCoerce, RequiredNullIsCoercedByType) {
    EXPECT_EQ(co(R"({"type":"object","required":["a"],"properties":{"a":{"type":"string"}}})", R"({"a":null})"),
              R"({"a":""})");
}

TEST(SchemaCoerce, OptionalNullDroppedInNestedObjects) {
    strv schema = R"({"type":"object","properties":{"o":{"type":"object","properties":{"x":{"type":"integer"}}}}})";
    EXPECT_EQ(co(schema, R"({"o":{"x":null,"y":2}})"), R"({"o":{"y":2}})");
}

// ===========================================================================
// coerce: pass 2, by type
// ===========================================================================

TEST(SchemaCoerce, NumericStringToInteger) {
    EXPECT_EQ(co(R"({"type":"integer"})", R"("5")"), "5");
    EXPECT_EQ(co(R"({"type":"integer"})", R"(" 7 ")"), "7");
    EXPECT_EQ(co(R"({"type":"integer"})", R"("-12")"), "-12");
}

TEST(SchemaCoerce, NonIntegralStringStaysForInteger) {
    EXPECT_EQ(co(R"({"type":"integer"})", R"("3.5")"), R"("3.5")");
}

TEST(SchemaCoerce, NumericStringToNumber) {
    EXPECT_EQ(co(R"({"type":"number"})", R"("2.5")"), "2.5");
    EXPECT_EQ(co(R"({"type":"number"})", R"("4")"), "4") << "integral → Int";
}

TEST(SchemaCoerce, NonNumericStringsStay) {
    EXPECT_EQ(co(R"({"type":"number"})", R"("abc")"), R"("abc")");
    EXPECT_EQ(co(R"({"type":"number"})", R"("")"), R"("")");
    EXPECT_EQ(co(R"({"type":"number"})", R"("  ")"), R"("  ")");
}

TEST(SchemaCoerce, BooleanAndNullToNumber) {
    EXPECT_EQ(co(R"({"type":"integer"})", "true"), "1");
    EXPECT_EQ(co(R"({"type":"number"})", "false"), "0");
    EXPECT_EQ(co(R"({"type":"integer"})", "null"), "0");
}

TEST(SchemaCoerce, ToBoolean) {
    EXPECT_EQ(co(R"({"type":"boolean"})", R"("true")"), "true");
    EXPECT_EQ(co(R"({"type":"boolean"})", R"("false")"), "false");
    EXPECT_EQ(co(R"({"type":"boolean"})", "1"), "true");
    EXPECT_EQ(co(R"({"type":"boolean"})", "0"), "false");
    EXPECT_EQ(co(R"({"type":"boolean"})", "null"), "false");
    EXPECT_EQ(co(R"({"type":"boolean"})", R"("yes")"), R"("yes")");
    EXPECT_EQ(co(R"({"type":"boolean"})", "2"), "2");
}

TEST(SchemaCoerce, ToString) {
    EXPECT_EQ(co(R"({"type":"string"})", "1"), R"("1")");
    EXPECT_EQ(co(R"({"type":"string"})", "2.5"), R"("2.5")");
    EXPECT_EQ(co(R"({"type":"string"})", "true"), R"("true")");
    EXPECT_EQ(co(R"({"type":"string"})", "null"), R"("")");
    EXPECT_EQ(co(R"({"type":"string"})", "[1]"), "[1]") << "arrays aren't stringified";
}

TEST(SchemaCoerce, ToNull) {
    EXPECT_EQ(co(R"({"type":"null"})", R"("")"), "null");
    EXPECT_EQ(co(R"({"type":"null"})", "0"), "null");
    EXPECT_EQ(co(R"({"type":"null"})", "false"), "null");
    EXPECT_EQ(co(R"({"type":"null"})", R"("x")"), R"("x")");
}

TEST(SchemaCoerce, SingleValueWrapsIntoArray) {
    EXPECT_EQ(co(R"({"type":"array"})", R"("a")"), R"(["a"])");
    EXPECT_EQ(co(R"({"type":"array","items":{"type":"integer"}})", R"("5")"), "[5]");
}

TEST(SchemaCoerce, ArrayItemsAreCoerced) {
    EXPECT_EQ(co(R"({"type":"array","items":{"type":"integer"}})", R"(["1",2,"x"])"), R"([1,2,"x"])");
}

TEST(SchemaCoerce, MatchingValuesAreUnchanged) {
    EXPECT_EQ(co(R"({"type":"string"})", R"("5")"), R"("5")");
    EXPECT_EQ(co(R"({"type":"integer"})", "5"), "5");
    EXPECT_EQ(co(R"({"type":["string","integer"]})", R"("5")"), R"("5")") << "already matches string";
}

TEST(SchemaCoerce, TypeArrayTriesTypesInOrder) {
    EXPECT_EQ(co(R"({"type":["integer","null"]})", R"("5")"), "5");
    EXPECT_EQ(co(R"({"type":["integer","null"]})", R"("")"), "null");
    EXPECT_EQ(co(R"({"type":["boolean","integer"]})", R"("1")"), "1") << "boolean only takes \"true\"/\"false\"/1/0";
}

TEST(SchemaCoerce, PropertiesAndAdditionalPropertiesAreCoerced) {
    strv schema = R"({"type":"object","properties":{"n":{"type":"integer"}},
        "additionalProperties":{"type":"string"}})";
    EXPECT_EQ(co(schema, R"({"n":"3","x":4,"y":"s"})"), R"({"n":3,"x":"4","y":"s"})");
}

TEST(SchemaCoerce, AnyOfTakesTheFirstBranchThatValidates) {
    EXPECT_EQ(co(R"({"anyOf":[{"type":"integer"},{"type":"boolean"}]})", R"("true")"), "true");
    EXPECT_EQ(co(R"({"oneOf":[{"type":"integer"},{"type":"boolean"}]})", R"("4")"), "4");
}

TEST(SchemaCoerce, AnyOfKeepsAValueABranchAlreadyAccepts) {
    EXPECT_EQ(co(R"({"anyOf":[{"type":"string"},{"type":"integer"}]})", R"("5")"), R"("5")");
}

TEST(SchemaCoerce, UncoercibleValueIsLeftAsIs) {
    EXPECT_EQ(co(R"({"type":"object"})", R"("x")"), R"("x")");
    EXPECT_EQ(co(R"({"type":"integer"})", "[1]"), "[1]");
}

TEST(SchemaCoerce, InputIsNotModified) {
    Value schema = js(R"({"type":"object","properties":{"n":{"type":"integer"},"o":{"type":"string"}}})");
    Value value = js(R"({"n":"3","o":null})");
    Value copy = value;
    Value out = coerce(schema, value);
    EXPECT_EQ(value, copy);
    EXPECT_EQ(to_json(out), R"({"n":3})");
}

// ===========================================================================
// coerce_and_validate
// ===========================================================================

TEST(CoerceAndValidate, ReturnsTheCoercedValue) {
    // Pi's read tool schema with a model's sloppy arguments.
    strv schema = R"({"type":"object","properties":{
        "path":{"type":"string"},"offset":{"type":"number"},"limit":{"type":"number"}},
        "required":["path"]})";
    auto r = coerce_and_validate(js(schema), js(R"({"path":"a.txt","offset":"5","limit":null})"));
    ASSERT_TRUE(r.has_value());
    EXPECT_EQ(to_json(*r), R"({"path":"a.txt","offset":5})");
}

TEST(CoerceAndValidate, ErrorsDescribeTheCoercedValue) {
    strv schema = R"({"type":"object","required":["path"],"properties":{"n":{"type":"integer"}}})";
    auto r = coerce_and_validate(js(schema), js(R"({"n":"abc"})"));
    ASSERT_FALSE(r.has_value());
    EXPECT_EQ(r.error(), (vec<SchemaError>{E("/path", "required", "missing"),
                                           E("/n", "type", "expected integer, got string")}));
}

TEST(CoerceAndValidate, ValidValuePassesUnchanged) {
    auto r = coerce_and_validate(js(R"({"type":"object"})"), js(R"({"a":[1,{"b":null}]})"));
    ASSERT_TRUE(r.has_value());
    EXPECT_EQ(to_json(*r), R"({"a":[1,{"b":null}]})");
}

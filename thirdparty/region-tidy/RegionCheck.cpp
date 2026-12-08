// The region checker (CODING 5): the rule that keeps a pointer from
// outliving the arena it points into, read from the marks in src/region.h.
//
//   regions           a pointer stored in a field points into the
//                         field's region or one enclosing it; a container is
//                         made where its mark says; nothing from a scratch
//                         scope leaves it; only a region's owner empties it
//   regions-unmarked  a pointer or container field with no mark
//
// What it knows of a value is local: where an arena push took it from, a
// marked field it was read from, a local it was kept in. Owned regions are
// identified by their object path; possible provenance is joined across an
// `if` and conditional expressions. A store into a marked field must have
// known provenance; external boundaries need an explicit annotation.

#include "RegionCheck.h"

#include "clang/AST/ASTContext.h"
#include "clang/AST/Attr.h"
#include "clang/AST/RecursiveASTVisitor.h"
#include "clang/ASTMatchers/ASTMatchFinder.h"
#include "clang/Lex/Lexer.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/MemoryBuffer.h"
#include "llvm/Support/raw_ostream.h"

#include <algorithm>
#include <cctype>
#include <map>
#include <set>
#include <string>

using namespace clang;
using namespace clang::ast_matchers;

namespace region_tidy {

namespace {

//////////////////////////////
// The project's names

/// What the project calls its arena and the calls around it; options, with
/// ngapi's names by default.
struct Vocabulary {
        std::string arenaType = "arena"; // the struct an arena is
        std::string scopeType; // a struct whose initializer's first element
                               // is an arena it resets at scope exit
        std::string scratchBegin; // f(..., &s): s's arena fields are a scope
        std::set<std::string> emptying = {"arena_clear", "arena_release",
                                          "arena_trim"};
        std::string vendor = "third_party"; // beneath the root, not ours
        bool unmarkedIsOwner = false; // an unmarked field is NG_IN(owner)
        std::string scopeBegin = "arena_temp_begin"; // T s = f(a): a scope on a
        std::string pushPrefix = "arena_push"; // f(a, ...): memory in a
        std::string contextType = "eve"; // its arena, tick and commit regions
        std::string contextArena = "eve_arena"; // f(...): the context's arena
        std::string poolType = "eve_pool"; // f(&pool, ...): memory in the pool
        // Held by value, yet pointing: a container
        std::set<std::string> containers = {"chunks",     "table",
                                            "eve_array",  "eve_batch",
                                            "eve_pool",   "eve_schema",
                                            "eve_trace"};
        // f(&container, a): the container made in a
        std::set<std::string> containerInits = {"chunks_init",
                                                "chunks_init_default",
                                                "table_init", "eve_list_init"};
        // f(&container, ...): an element, where the container is
        std::set<std::string> elementPrefixes = {"chunks_push", "chunks_at"};
        std::string batchInit = "eve_batch_init"; // f(&batch, a): made in a
        // x->batch = f(..., into, ...): made in the argument at its index
        std::map<std::string, unsigned> batchMakers = {
                {"eve_batch_consolidate", 2}, {"eve_batch_sort_on", 3}};
};

Vocabulary vocab;

std::set<std::string> listed(StringRef list)
{
        std::set<std::string> out;

        while (!list.empty()) {
                auto part = list.split(';');

                if (!part.first.trim().empty()) {
                        out.insert(part.first.trim().str());
                }

                list = part.second;
        }

        return out;
}

std::string listing(const std::set<std::string> &names)
{
        std::string out;

        for (const std::string &n : names) {
                out += (out.empty() ? "" : ";") + n;
        }

        return out;
}

void readVocabulary(clang::tidy::ClangTidyCheck::OptionsView &options)
{
        Vocabulary ngapi;

        vocab.arenaType = options.getLocalOrGlobal("ArenaType", "arena").str();
        vocab.scopeType = options.getLocalOrGlobal("ScopeType", "").str();
        vocab.scratchBegin = options.getLocalOrGlobal("ScratchBegin", "").str();
        vocab.vendor =
                options.getLocalOrGlobal("VendorDirectory", "third_party").str();
        vocab.unmarkedIsOwner =
                options.getLocalOrGlobal("UnmarkedIsOwner", false);
        vocab.emptying = listed(options.getLocalOrGlobal(
                "EmptyingFunctions", listing(ngapi.emptying)));
        vocab.scopeBegin =
                options.getLocalOrGlobal("ScopeBegin", ngapi.scopeBegin).str();
        vocab.pushPrefix =
                options.getLocalOrGlobal("PushPrefix", ngapi.pushPrefix).str();
        vocab.contextType =
                options.getLocalOrGlobal("ContextType", ngapi.contextType).str();
        vocab.contextArena =
                options.getLocalOrGlobal("ContextArena", ngapi.contextArena)
                        .str();
        vocab.poolType =
                options.getLocalOrGlobal("PoolType", ngapi.poolType).str();
        vocab.containers = listed(options.getLocalOrGlobal(
                "ContainerTypes", listing(ngapi.containers)));
        vocab.containerInits = listed(options.getLocalOrGlobal(
                "ContainerInits", listing(ngapi.containerInits)));
        vocab.elementPrefixes = listed(options.getLocalOrGlobal(
                "ElementFunctions", listing(ngapi.elementPrefixes)));
        vocab.batchInit =
                options.getLocalOrGlobal("BatchInit", ngapi.batchInit).str();

        // `name:index;...`
        std::string makers;

        for (const auto &[name, at] : ngapi.batchMakers) {
                makers += (makers.empty() ? "" : ";") + name + ":" +
                          std::to_string(at);
        }

        vocab.batchMakers.clear();

        for (const std::string &one :
             listed(options.getLocalOrGlobal("BatchMakers", makers))) {
                auto [name, at] = StringRef(one).split(':');
                unsigned index = 0;

                if (!at.getAsInteger(10, index)) {
                        vocab.batchMakers[name.str()] = index;
                }
        }
}

void storeVocabulary(clang::tidy::ClangTidyCheck::OptionsView &options,
                     clang::tidy::ClangTidyOptions::OptionMap &map)
{
        std::string makers;

        for (const auto &[name, at] : vocab.batchMakers) {
                makers += (makers.empty() ? "" : ";") + name + ":" +
                          std::to_string(at);
        }

        options.store(map, "ArenaType", vocab.arenaType);
        options.store(map, "ScopeType", vocab.scopeType);
        options.store(map, "ScratchBegin", vocab.scratchBegin);
        options.store(map, "EmptyingFunctions", listing(vocab.emptying));
        options.store(map, "VendorDirectory", vocab.vendor);
        options.store(map, "UnmarkedIsOwner", vocab.unmarkedIsOwner);
        options.store(map, "ScopeBegin", vocab.scopeBegin);
        options.store(map, "PushPrefix", vocab.pushPrefix);
        options.store(map, "ContextType", vocab.contextType);
        options.store(map, "ContextArena", vocab.contextArena);
        options.store(map, "PoolType", vocab.poolType);
        options.store(map, "ContainerTypes", listing(vocab.containers));
        options.store(map, "ContainerInits", listing(vocab.containerInits));
        options.store(map, "ElementFunctions", listing(vocab.elementPrefixes));
        options.store(map, "BatchInit", vocab.batchInit);
        options.store(map, "BatchMakers", makers);
}

bool isPointerish(QualType t);
bool isArena(QualType t);

/// The file a location is in, by its real path: every file that includes a
/// header names it alike.
std::string pathOf(const SourceManager &sm, SourceLocation loc)
{
        std::string path = sm.getFilename(loc).str();

        if (auto ref = sm.getFileEntryRefForID(sm.getFileID(loc))) {
                StringRef real = ref->getFileEntry().tryGetRealPathName();

                if (!real.empty()) {
                        path = real.str();
                }
        }

        std::replace(path.begin(), path.end(), '\\', '/');
        return path;
}

/// An arena held by value: the struct holding it owns that region.
bool isArenaValue(QualType t)
{
        const auto *rt = t.getCanonicalType()->getAs<RecordType>();

        return rt && rt->getDecl()->getName() == vocab.arenaType;
}

//////////////////////////////
// Marks

struct Mark {
        enum Kind { None, In, Region, Host } kind = None;
        std::string name; // In's region
};

/// Whether the field carries a mark of its own.
bool annotated(const FieldDecl *f)
{
        for (const auto *a : f->specific_attrs<AnnotateAttr>()) {
                if (a->getAnnotation().starts_with("region.")) {
                        return true;
                }
        }

        return false;
}

Mark markOf(const FieldDecl *f)
{
        Mark m;

        if (!annotated(f)) {
                if (isArenaValue(f->getType())) {
                        m.kind = Mark::Region;
                } else if (vocab.unmarkedIsOwner &&
                           isPointerish(f->getType()) &&
                           !isArena(f->getType())) { // a handle names any
                        m.kind = Mark::In;
                        m.name = "owner";
                }

                return m;
        }

        for (const auto *a : f->specific_attrs<AnnotateAttr>()) {
                StringRef s = a->getAnnotation();

                if (s.consume_front("region.in.")) {
                        m.kind = Mark::In;
                        m.name = s.str();
                } else if (s == "region.own") {
                        m.kind = Mark::Region;
                } else if (s == "region.host" || s == "region.borrowed") {
                        m.kind = Mark::Host; // outlives the holder, either way
                }
        }

        return m;
}

std::string recordName(const RecordDecl *r)
{
        // `typedef struct { ... } T`: the typedef names it.
        if (r->getName().empty()) {
                if (const TypedefNameDecl *td = r->getTypedefNameForAnonDecl()) {
                        return td->getName().str();
                }
        }

        return r->getName().str();
}

/// The region an arena field of a struct is: the context's own three by
/// name, any other an owned one.
std::string regionField(const FieldDecl *f)
{
        std::string t = recordName(f->getParent());
        std::string n = f->getName().str();

        if (t == vocab.contextType) {
                if (n == "arena") {
                        return "context";
                }

                if (n == "tick" || n == "commit") {
                        return n;
                }
        }

        return "owned:" + t + "." + n;
}

/// A name in `EVE_IN(name)` on a field of `r`: its own region field of that
/// name, or else the context's region.
std::string resolve(const RecordDecl *r, const std::string &name)
{
        // `owner.field`: a region another struct owns.
        if (name.find('.') != std::string::npos) {
                return "owned:" + name;
        }

        for (const FieldDecl *g : r->fields()) {
                if (g->getName() == name && markOf(g).kind == Mark::Region) {
                        return regionField(g);
                }
        }

        return name;
}

/// Where the memory a marked field points into, or holds, is.
std::string regionOf(const FieldDecl *f)
{
        Mark m = markOf(f);

        switch (m.kind) {
        case Mark::In:
                // The holder's region, which only the holder knows.
                if (m.name == "owner") {
                        return "";
                }

                return resolve(f->getParent(), m.name);
        case Mark::Region:
                return regionField(f);
        case Mark::Host:
                return "host";
        default:
                return "";
        }
}

/// The region a parameter marked `EVE_IN` is in: one of the context's.
std::string paramRegion(const ParmVarDecl *p)
{
        // Marked where the function is declared, which is the header's
        // prototype more often than the definition: every declaration of it
        // is asked.
        const auto *fd = dyn_cast<FunctionDecl>(p->getDeclContext());
        unsigned i = p->getFunctionScopeIndex();

        if (!fd) {
                return "";
        }

        for (const FunctionDecl *d : fd->redecls()) {
                if (i >= d->getNumParams()) {
                        continue;
                }

                for (const auto *a :
                     d->getParamDecl(i)->specific_attrs<AnnotateAttr>()) {
                        StringRef s = a->getAnnotation();

                        if (s.consume_front("region.in.")) {
                                std::string name = s.str();

                                return name.find('.') != std::string::npos
                                               ? "owned:" + name
                                               : name;
                        }
                }
        }

        return "";
}

std::string declaredRegion(const VarDecl *v)
{
        for (const auto *a : v->specific_attrs<AnnotateAttr>()) {
                StringRef s = a->getAnnotation();

                if (s.consume_front("region.in.")) {
                        std::string name = s.str();

                        return name.find('.') != std::string::npos
                                       ? "owned:" + name
                                       : name;
                }
        }

        return "";
}

int rank(const std::string &r)
{
        if (r == "context") {
                return 0;
        }

        if (r == "commit") {
                return 1;
        }

        if (r == "tick") {
                return 2;
        }

        // A scratch region from outside, or a scope opened in the function
        // at hand: either is the innermost there is.
        if (r == "scratch" || r == "scope") {
                return 3;
        }

        return -1; // owned
}

std::set<std::string> alternatives(const std::string &r)
{
        std::set<std::string> out;
        StringRef rest(r);

        if (!rest.consume_front("either:")) {
                out.insert(r);
                return out;
        }

        while (!rest.empty()) {
                auto part = rest.split('|');
                out.insert(part.first.str());
                rest = part.second;
        }

        return out;
}

std::string joined(const std::string &a, const std::string &b)
{
        if (a == b) {
                return a;
        }

        std::set<std::string> all = alternatives(a.empty() ? "unknown" : a);
        std::set<std::string> bs = alternatives(b.empty() ? "unknown" : b);

        all.insert(bs.begin(), bs.end());

        std::string out = "either:";
        bool first = true;

        for (const std::string &r : all) {
                if (!first) {
                        out += '|';
                }

                out += r;
                first = false;
        }

        return out;
}

/// Whether memory in `from` may be pointed at from `to`: `from` is `to`, or
/// encloses it. The context's encloses everything; an owned region is held
/// only by its owner.
bool outlives(const std::string &from, const std::string &to)
{
        if (from.rfind("either:", 0) == 0) {
                for (const std::string &one : alternatives(from)) {
                        if (!outlives(one, to)) {
                                return false;
                        }
                }

                return true;
        }

        if (from == to || from == "context" || from == "host" ||
            from == "null") {
                return true;
        }

        int f = rank(from);
        int t = rank(to);

        return f >= 0 && t >= 0 && f <= t;
}

bool isArena(QualType t)
{
        t = t.getCanonicalType();

        if (!t->isPointerType()) {
                return false;
        }

        const auto *rt = t->getPointeeType()->getAs<RecordType>();

        return rt && rt->getDecl()->getName() == vocab.arenaType;
}

/// A pointer to the context, `struct eve *`, which is its own region.
bool isContext(QualType t)
{
        t = t.getCanonicalType();

        if (!t->isPointerType()) {
                return false;
        }

        const auto *rt = t->getPointeeType()->getAs<RecordType>();

        return rt && rt->getDecl()->getName() == vocab.contextType;
}

bool isPool(QualType t)
{
        t = t.getCanonicalType();

        if (!t->isPointerType()) {
                return false;
        }

        const auto *rt = t->getPointeeType()->getAs<RecordType>();

        return rt && rt->getDecl()->getName() == vocab.poolType;
}

/// Where what a function returns points, when the function says:
/// `EVE_IN(region)` on its declaration.
std::string returnRegion(const FunctionDecl *fd)
{
        for (const FunctionDecl *d : fd->redecls()) {
                for (const auto *a : d->specific_attrs<AnnotateAttr>()) {
                        StringRef s = a->getAnnotation();

                        if (s.consume_front("region.in.")) {
                                std::string name = s.str();

                                return name.find('.') != std::string::npos
                                               ? "owned:" + name
                                               : name;
                        }
                }
        }

        return "";
}

bool isPointerish(QualType t)
{
        t = t.getCanonicalType();

        if (t->isArrayType()) {
                t = cast<ArrayType>(t.getTypePtr())->getElementType()
                            .getCanonicalType();
        }

        if (t->isPointerType()) {
                return !t->getPointeeType()->isFunctionType();
        }

        if (const auto *rt = t->getAs<RecordType>()) {
                return vocab.containers.count(rt->getDecl()->getName().str()) > 0;
        }

        return false;
}

//////////////////////////////
// One function at a time

const Expr *strip(const Expr *e)
{
        while (e) {
                e = e->IgnoreParenImpCasts();

                if (const auto *c = dyn_cast<CStyleCastExpr>(e)) {
                        e = c->getSubExpr();
                        continue;
                }

                // `arena_push_array` zeroes through memset, which hands its
                // first argument back.
                if (const auto *call = dyn_cast<CallExpr>(e)) {
                        if (const FunctionDecl *fd = call->getDirectCallee()) {
                                StringRef n = fd->getName();

                                if ((n == "memset" || n == "__builtin_memset") &&
                                    call->getNumArgs() > 0) {
                                        e = call->getArg(0);
                                        continue;
                                }
                        }
                }

                return e;
        }

        return e;
}

const FieldDecl *fieldOf(const Expr *e)
{
        e = strip(e);

        if (const auto *u = dyn_cast<UnaryOperator>(e)) {
                if (u->getOpcode() == UO_AddrOf) {
                        return fieldOf(u->getSubExpr());
                }
        }

        if (const auto *a = dyn_cast<ArraySubscriptExpr>(e)) {
                return fieldOf(a->getBase());
        }

        if (const auto *m = dyn_cast<MemberExpr>(e)) {
                return dyn_cast<FieldDecl>(m->getMemberDecl());
        }

        return nullptr;
}

/// The member access itself, rather than only its declaration. Owned regions
/// belong to an object, so `a->arena` and `b->arena` must remain distinct even
/// though both name the same FieldDecl.
const MemberExpr *memberOf(const Expr *e)
{
        e = strip(e);

        if (const auto *u = dyn_cast<UnaryOperator>(e)) {
                if (u->getOpcode() == UO_AddrOf) {
                        return memberOf(u->getSubExpr());
                }
        }

        if (const auto *a = dyn_cast<ArraySubscriptExpr>(e)) {
                return memberOf(a->getBase());
        }

        return dyn_cast<MemberExpr>(e);
}

bool ownsRegionNamed(const RecordDecl *r, const std::string &name)
{
        for (const FieldDecl *f : r->fields()) {
                if (f->getName() == name && markOf(f).kind == Mark::Region) {
                        return true;
                }
        }

        return false;
}

/// An arena handle of `r` called `name`: an arena pointer it does not own,
/// naming whichever region it is given.
const FieldDecl *handleNamed(const RecordDecl *r, const std::string &name)
{
        for (const FieldDecl *f : r->fields()) {
                if (f->getName() == name && isArena(f->getType()) &&
                    markOf(f).kind != Mark::Region) {
                        return f;
                }
        }

        return nullptr;
}

const VarDecl *localOf(const Expr *e)
{
        e = strip(e);

        if (const auto *u = dyn_cast<UnaryOperator>(e)) {
                if (u->getOpcode() == UO_AddrOf) {
                        return localOf(u->getSubExpr());
                }
        }

        if (const auto *d = dyn_cast<DeclRefExpr>(e)) {
                const auto *v = dyn_cast<VarDecl>(d->getDecl());

                if (v && v->hasLocalStorage()) {
                        return v;
                }
        }

        return nullptr;
}

/// The variable a member access starts from: `p` in `p->a.b`.
const DeclRefExpr *baseOf(const Expr *e)
{
        e = strip(e);

        while (true) {
                if (const auto *m = dyn_cast<MemberExpr>(e)) {
                        e = strip(m->getBase());
                } else if (const auto *a = dyn_cast<ArraySubscriptExpr>(e)) {
                        e = strip(a->getBase());
                } else if (const auto *u = dyn_cast<UnaryOperator>(e)) {
                        if (u->getOpcode() != UO_Deref) {
                                return nullptr;
                        }

                        e = strip(u->getSubExpr());
                } else {
                        return dyn_cast<DeclRefExpr>(e);
                }
        }
}

/// A field kept in region `region`, if the translation unit has one: what a
/// scope opened on that region's arena would take back when it closes, if a
/// call made inside the scope added to it - a call the checker may not see,
/// through a host's callback. A field marked `scratch` lives in a scope; an
/// arena handle's mark says which region the arena is, not what is in it.
const FieldDecl *keptIn(ASTContext &ctx, const std::string &region)
{
        struct Fields : RecursiveASTVisitor<Fields> {
                const std::string &region;
                const FieldDecl *found = nullptr;

                explicit Fields(const std::string &region) : region(region) {}

                bool VisitFieldDecl(FieldDecl *f)
                {
                        Mark m = markOf(f);

                        if (m.kind == Mark::In && m.name != "owner" &&
                            !isArena(f->getType()) && regionOf(f) == region) {
                                found = f;
                                return false;
                        }

                        return true;
                }
        } fields(region);

        fields.TraverseDecl(ctx.getTranslationUnitDecl());

        return fields.found;
}

class Walk : public RecursiveASTVisitor<Walk> {
      public:
        Walk(clang::tidy::ClangTidyCheck &check, ASTContext &ctx,
             const FunctionDecl *fn, Suggestions *suggestions,
             const Given &given, Given *learn,
             const std::set<const FunctionDecl *> &callable)
                : check(check), ctx(ctx), fn(fn), suggestions(suggestions),
                  given(given), learn(learn), learning(learn != nullptr),
                  callable(callable)
        {
        }

        /// RecursiveASTVisitor otherwise walks the then arm followed by the
        /// else arm and leaves the locals as if only the latter ran. Preserve
        /// both possible states at the join.
        bool TraverseIfStmt(IfStmt *s)
        {
                if (s->getInit() && !TraverseStmt(s->getInit())) {
                        return false;
                }

                if (s->getCond() && !TraverseStmt(s->getCond())) {
                        return false;
                }

                auto before = locals;
                auto handlesBefore = handles;

                if (s->getThen() && !TraverseStmt(s->getThen())) {
                        return false;
                }

                auto afterThen = locals;
                auto handlesThen = handles;
                locals = before;
                handles = handlesBefore;

                if (s->getElse() && !TraverseStmt(s->getElse())) {
                        return false;
                }

                auto afterElse = locals;
                locals = joinedLocals(afterThen, afterElse);

                // A handle given an arena on one arm names its own on the
                // other.
                std::map<std::string, std::string> joinedHandles;

                for (const auto *side : {&handlesThen, &handles}) {
                        for (const auto &item : *side) {
                                auto a = handlesThen.find(item.first);
                                auto b = handles.find(item.first);
                                std::string own = "named:" + item.first;

                                joinedHandles[item.first] = joined(
                                        a != handlesThen.end() ? a->second : own,
                                        b != handles.end() ? b->second : own);
                        }
                }

                handles = joinedHandles;
                return true;
        }

        bool VisitVarDecl(VarDecl *v)
        {
                if (!v->hasLocalStorage()) {
                        return true;
                }

                // Declared without a value, a local that says where it
                // points is that, each value given it held to it.
                if (!v->getInit()) {
                        std::string said = isa<ParmVarDecl>(v)
                                                   ? std::string()
                                                   : declaredRegion(v);

                        if (!said.empty()) {
                                locals[v] = said;
                        }

                        return true;
                }

                // `EVE_SCRATCH(scope, a)`: what is pushed on `a` from here
                // on is the scope's.
                if (const auto *call = dyn_cast<CallExpr>(strip(v->getInit()))) {
                        const FunctionDecl *fd = call->getDirectCallee();

                        if (fd && fd->getName() == vocab.scopeBegin &&
                            call->getNumArgs() == 1) {
                                scopeOn(call->getArg(0), call->getBeginLoc());
                                scratch.insert(text(call->getArg(0)));
                                return true;
                        }
                }

                // A scope struct, `{ arena, mark }`, that resets the arena when
                // it goes: the same.
                if (const auto *rt = v->getType()->getAs<RecordType>()) {
                        const auto *init =
                                dyn_cast<InitListExpr>(strip(v->getInit()));

                        if (!vocab.scopeType.empty() &&
                            recordName(rt->getDecl()) == vocab.scopeType && init &&
                            init->getNumInits() > 0 &&
                            isArena(init->getInit(0)->getType())) {
                                scopeOn(init->getInit(0), v->getLocation());
                                scratch.insert(text(init->getInit(0)));
                                return true;
                        }
                }

                std::string r = valueRegion(v->getInit());
                std::string said = declaredRegion(v);

                if (!said.empty()) {
                        if (!r.empty() && !outlives(r, said)) {
                                if (!learning) {
                                        check.diag(v->getLocation(),
                                                   "'%0' says it points into %1, but "
                                                   "is initialized with memory in %2")
                                                << v->getName() << show(said)
                                                << show(r);
                                }
                        }

                        locals[v] = said;
                } else if (!r.empty()) {
                        locals[v] = r;
                }

                // A by-value view of a struct keeps the identity of the
                // object it copied. `struct parser inner = *p`, for example,
                // leaves `inner.pool` pointing at the same owned pool as
                // `p->pool`.
                if (!v->getType()->isPointerType()) {
                        const Expr *init = strip(v->getInit());

                        if (const auto *u = dyn_cast<UnaryOperator>(init)) {
                                if (u->getOpcode() == UO_Deref) {
                                        aliases[v] = objectKey(u->getSubExpr());
                                }
                        } else if (const VarDecl *from = localOf(init)) {
                                auto alias = aliases.find(from);

                                if (alias != aliases.end()) {
                                        aliases[v] = alias->second;
                                }
                        }
                }

                // `T v = { .f = x }`: a store into each field it names, kept
                // in v until it is copied somewhere. `T w = v`: v's, kept in w.
                {
                        const Expr *r = strip(v->getInit());

                        if (const auto *c = dyn_cast<CompoundLiteralExpr>(r)) {
                                r = c->getInitializer();
                        }

                        if (const auto *list = dyn_cast<InitListExpr>(r)) {
                                initialized(list, ownKey(v), nullptr, "", nullptr,
                                            v);
                        } else if (const VarDecl *from = localStruct(r)) {
                                copyInto(from, v, ownKey(v));
                        }
                }

                // A struct made with an arena in it, or by a call given one,
                // carries the arena.
                if (const auto *init =
                            dyn_cast<InitListExpr>(strip(v->getInit()))) {
                        for (const Expr *e : init->inits()) {
                                if (e && isArena(e->getType())) {
                                        carried[v].insert(text(e));
                                }
                        }
                } else if (const auto *call =
                                   dyn_cast<CallExpr>(strip(v->getInit()))) {
                        for (const Expr *e : call->arguments()) {
                                if (isArena(e->getType())) {
                                        carried[v].insert(text(e));
                                }
                        }
                }

                return true;
        }

        bool VisitBinaryOperator(BinaryOperator *b)
        {
                if (b->getOpcode() != BO_Assign) {
                        return true;
                }

                const Expr *lhs = strip(b->getLHS());
                std::string src = valueRegion(b->getRHS());

                // A whole struct assigned: `*p = (T){ .f = x }` stores into
                // each field it names, `*p = v` what was stored in local v.
                // Into a local struct, by `.` only, they wait there.
                {
                        const Expr *r = strip(b->getRHS());

                        if (const auto *c = dyn_cast<CompoundLiteralExpr>(r)) {
                                r = c->getInitializer();
                        }

                        const auto *list = dyn_cast<InitListExpr>(r);
                        const VarDecl *from = localStruct(r);
                        std::vector<Pending> was;

                        if (from && pending.count(from)) {
                                was = pending[from];
                        }

                        // All of a local struct: what it held before goes.
                        if (const VarDecl *whole = localStruct(lhs)) {
                                pending.erase(whole);
                        }

                        if (from) {
                                pending[from] = was;
                        }

                        if (list || (from && !was.empty())) {
                                const Expr *base = lhs;
                                std::string holder;
                                const auto *u = dyn_cast<UnaryOperator>(lhs);

                                if (u && u->getOpcode() == UO_Deref) {
                                        base = u->getSubExpr();
                                        holder = valueRegion(base);
                                } else if (const auto *a =
                                                   dyn_cast<ArraySubscriptExpr>(lhs)) {
                                        holder = valueRegion(a->getBase());
                                } else if (const auto *m = dyn_cast<MemberExpr>(lhs)) {
                                        holder = holderRegion(m);
                                }

                                const Expr *e = lhs;

                                while (isa<MemberExpr>(e) &&
                                       !cast<MemberExpr>(e)->isArrow()) {
                                        e = strip(cast<MemberExpr>(e)->getBase());
                                }

                                const VarDecl *into = localStruct(e);

                                if (list) {
                                        initialized(list, objectKey(lhs), base,
                                                    holder, into ? nullptr : lhs,
                                                    into);
                                } else if (into) {
                                        copyInto(from, into, objectKey(lhs));
                                } else {
                                        copyOut(from, objectKey(lhs), base, holder);
                                }
                        }
                }

                // Kept in a local: the local is where the value is from -
                // unless it says where it points, which each value given it
                // is held to, as its initializer is.
                if (const VarDecl *v = localOf(lhs)) {
                        // A parameter's mark is its function's to place.
                        std::string said = isa<ParmVarDecl>(v)
                                                   ? std::string()
                                                   : declaredRegion(v);

                        if (!said.empty()) {
                                if (!src.empty() && !outlives(src, said)) {
                                        if (!learning) {
                                                check.diag(b->getOperatorLoc(),
                                                           "'%0' says it points into "
                                                           "%1, but is given memory "
                                                           "in %2")
                                                        << v->getName() << show(said)
                                                        << show(src);
                                        }
                                }

                                locals[v] = said;
                        } else if (!src.empty()) {
                                locals[v] = src;
                        }

                        return true;
                }

                if (const auto *m = dyn_cast<MemberExpr>(lhs)) {
                        const auto *f = dyn_cast<FieldDecl>(m->getMemberDecl());

                        // A function returning a batch fills it from its
                        // `into` arena. A marked batch field says which arena
                        // that must be, just as a marked container does at
                        // its initializer below.
                        if (f) {
                                const auto *call = dyn_cast<CallExpr>(
                                        strip(b->getRHS()));
                                const FunctionDecl *fd =
                                        call ? call->getDirectCallee() : nullptr;
                                auto maker = fd ? vocab.batchMakers.find(
                                                          fd->getName().str())
                                                : vocab.batchMakers.end();

                                if (maker != vocab.batchMakers.end() &&
                                    call->getNumArgs() > maker->second) {
                                        madeIn(call, f,
                                               call->getArg(maker->second), m);
                                }
                        }

                        // An arena in a local handed to a struct as its own:
                        // from here on the local is that region. One held by
                        // value moves, and what was pushed on it is the
                        // struct's region too.
                        const VarDecl *given = localOf(b->getRHS());

                        if (f && given &&
                            (isArena(given->getType()) ||
                             isArenaValue(given->getType())) &&
                            markOf(f).kind == Mark::Region) {
                                std::string to = memberRegion(m);

                                if (isArenaValue(given->getType())) {
                                        std::string from =
                                                "local:" +
                                                given->getName().str();

                                        for (auto &l : locals) {
                                                if (l.second == from) {
                                                        l.second = to;
                                                }
                                        }
                                }

                                locals[given] = to;
                        }

                        if (f && suggestions && !annotated(f) &&
                            isPointerish(f->getType()) &&
                            !isArenaValue(f->getType())) {
                                suggest(f, objectKey(m->getBase()),
                                        holderRegion(m),
                                        isArena(f->getType())
                                                ? arenaRegion(b->getRHS())
                                                : valueRegion(b->getRHS()),
                                        b->getOperatorLoc());
                        }

                        if (f && isArena(f->getType()) &&
                            markOf(f).kind == Mark::None) {
                                handles[objectKey(m)] = arenaRegion(b->getRHS());
                        }

                        // A field of a struct in a local: the struct holds it.
                        if (const DeclRefExpr *base = baseOf(lhs)) {
                                const auto *v = dyn_cast<VarDecl>(base->getDecl());

                                if (v && v->hasLocalStorage() &&
                                    !v->getType()->isPointerType() &&
                                    isArena(b->getRHS()->getType())) {
                                        carried[v].insert(text(b->getRHS()));
                                }

                                if (v && v->hasLocalStorage() &&
                                    !v->getType()->isPointerType()) {
                                        if (!src.empty() && src == "scope") {
                                                locals[v] = src;
                                        }

                                        // Within it, by `.` only: checked where
                                        // it is copied to.
                                        const Expr *e = lhs;

                                        while (isa<MemberExpr>(e) &&
                                               !cast<MemberExpr>(e)->isArrow()) {
                                                e = strip(cast<MemberExpr>(e)
                                                                  ->getBase());
                                        }

                                        if (f && e == base &&
                                            markOf(f).kind != Mark::Region) {
                                                pend(v, f, objectKey(m->getBase()),
                                                     b->getRHS(),
                                                     b->getOperatorLoc());
                                        }

                                        return true;
                                }
                        }

                        if (f && !src.empty() &&
                            markOf(f).kind != Mark::Region) {
                                stored(b->getOperatorLoc(), f,
                                       objectKey(m->getBase()), memberRegion(m),
                                       src);
                        }

                        const Expr *rhs = strip(b->getRHS());
                        while (const auto *chain = dyn_cast<BinaryOperator>(rhs)) {
                                if (chain->getOpcode() != BO_Assign) {
                                        break;
                                }

                                rhs = strip(chain->getRHS());
                        }

                        bool nothing =
                                rhs->isNullPointerConstant(
                                        ctx, Expr::NPC_ValueDependentIsNull) ||
                                isa<CompoundLiteralExpr>(rhs) ||
                                isa<InitListExpr>(rhs);

                        if (f && src.empty() && !nothing &&
                            isPointerish(f->getType())) {
                                Mark m = markOf(f);

                                if (m.kind == Mark::In && m.name != "owner") {
                                        if (!learning) {
                                                check.diag(b->getOperatorLoc(),
                                                           "cannot place memory stored "
                                                           "in '%0' from %1")
                                                        << f->getName()
                                                        << strip(b->getRHS())
                                                                   ->getStmtClassName();
                                        }
                                }
                        }

                        if (!f || markOf(f).kind == Mark::None) {
                                handedOut(b->getOperatorLoc(), lhs, src);
                        }

                        return true;
                }

                handedOut(b->getOperatorLoc(), lhs, src);
                return true;
        }

        bool VisitCallExpr(CallExpr *call)
        {
                const FunctionDecl *fd = call->getDirectCallee();

                if (!fd) {
                        return true;
                }

                // What this call gives a function only this file calls, or
                // one other files may call too, in its terms; "?" where it
                // cannot tell.
                const FunctionDecl *callee =
                        fd->getDefinition() ? fd->getDefinition() : fd;

                if (learn && (callable.count(fd->getCanonicalDecl()) ||
                              fd->isExternallyVisible())) {
                        for (unsigned i = 0; i < call->getNumArgs() &&
                                             i < callee->getNumParams();
                             i++) {
                                const Expr *a = call->getArg(i);

                                if (!isPointerish(
                                            callee->getParamDecl(i)->getType())) {
                                        continue;
                                }

                                std::string r = isArena(a->getType())
                                                        ? arenaRegion(a)
                                                        : valueRegion(a);

                                r = r.empty() ? "?"
                                              : calleeTerms(r, callee, call);

                                auto key = std::make_pair(fd->getCanonicalDecl(),
                                                          i);
                                auto it = learn->find(key);

                                if (it == learn->end()) {
                                        (*learn)[key] = r;
                                } else if (it->second != "?") {
                                        it->second = r == "?"
                                                             ? r
                                                             : joined(it->second,
                                                                      r);
                                }
                        }
                }

                StringRef n = fd->getName();

                if (n == vocab.batchInit && call->getNumArgs() >= 2) {
                        if (const VarDecl *v = localOf(call->getArg(0))) {
                                locals[v] = arenaRegion(call->getArg(1));
                        }

                        madeIn(call, fieldOf(call->getArg(0)),
                               call->getArg(1), memberOf(call->getArg(0)));
                        return true;
                }

                // A container is made where its mark says.
                if (vocab.containerInits.count(n.str()) &&
                    call->getNumArgs() >= 2) {
                        const FieldDecl *f = fieldOf(call->getArg(0));
                        const MemberExpr *m = memberOf(call->getArg(0));
                        std::string want = m ? memberRegion(m)
                                             : (f ? regionOf(f) : "");
                        std::string got = arenaRegion(call->getArg(1));

                        if (!want.empty() && !got.empty() && want != got) {
                                if (!learning) {
                                        check.diag(call->getBeginLoc(),
                                                   "'%0' is marked as in %1, but is "
                                                   "made in %2")
                                                << f->getName() << show(want)
                                                << show(got);
                                }
                        }

                        return true;
                }

                // `scratch_begin(..., &s)`: what is pushed on s's arenas
                // from here on is the scope's.
                if (!vocab.scratchBegin.empty() && n == vocab.scratchBegin &&
                    call->getNumArgs() >= 1) {
                        const auto *u = dyn_cast<UnaryOperator>(
                                strip(call->getArg(call->getNumArgs() - 1)));
                        const VarDecl *s = u && u->getOpcode() == UO_AddrOf
                                                   ? localOf(u->getSubExpr())
                                                   : nullptr;
                        const auto *rt =
                                s ? s->getType()->getAs<RecordType>() : nullptr;

                        if (rt) {
                                for (const FieldDecl *g : rt->getDecl()->fields()) {
                                        if (isArena(g->getType())) {
                                                scratch.insert(
                                                        s->getName().str() +
                                                        "." +
                                                        g->getName().str());
                                        }
                                }
                        }

                        return true;
                }

                // Only the owner empties a region. Popping back to where a
                // function itself began is a scope, as `EVE_SCRATCH` is.
                if (vocab.emptying.count(n.str()) && call->getNumArgs() >= 1) {
                        const FieldDecl *f = fieldOf(call->getArg(0));

                        if (f && markOf(f).kind == Mark::In) {
                                if (!learning) {
                                        check.diag(call->getBeginLoc(),
                                                   "%0 on '%1', a region lent to "
                                                   "'%2': only its owner empties it")
                                                << n << f->getName()
                                                << recordName(f->getParent());
                                }
                        }

                        return true;
                }

                // An argument where its parameter says: `EVE_IN` on a
                // parameter is what the callee may keep it as.
                for (unsigned i = 0;
                     i < call->getNumArgs() && i < fd->getNumParams(); i++) {
                        std::string want = instantiatedParamRegion(fd, i, call);
                        const Expr *a = call->getArg(i);
                        // An arena is the region it is, exactly; a pointer
                        // need only outlive where the callee keeps it.
                        bool arena = isArena(a->getType());
                        std::string got =
                                arena ? arenaRegion(a) : valueRegion(a);
                        bool fits = arena ? want == got : outlives(got, want);

                        if (!want.empty() && !got.empty() && !fits) {
                                if (!learning) {
                                        check.diag(a->getBeginLoc(),
                                                   "'%0' takes %1, and is given %2")
                                                << fd->getParamDecl(i)->getName()
                                                << show(want) << show(got);
                                }
                        }
                }

                // A struct handed to a call with an arena carries the arena:
                // the call may have filled it from there.
                for (const Expr *a : call->arguments()) {
                        if (!isArena(a->getType())) {
                                continue;
                        }

                        for (const Expr *b : call->arguments()) {
                                const auto *u = dyn_cast<UnaryOperator>(strip(b));

                                if (u && u->getOpcode() == UO_AddrOf) {
                                        if (const VarDecl *v = localOf(u)) {
                                                carried[v].insert(text(a));
                                        }
                                }
                        }
                }

                // Filled by a call given the scope's arena: what it put in
                // a local is the scope's.
                bool scoped = false;

                for (const Expr *a : call->arguments()) {
                        if (scratch.count(text(a))) {
                                scoped = true;
                        }

                        // Or in a struct handed to it.
                        const VarDecl *v = localOf(a);
                        auto it = v ? carried.find(v) : carried.end();

                        if (it != carried.end()) {
                                for (const std::string &arena : it->second) {
                                        if (scratch.count(arena)) {
                                                scoped = true;
                                        }
                                }
                        }
                }

                if (scoped) {
                        for (const Expr *a : call->arguments()) {
                                const auto *u = dyn_cast<UnaryOperator>(strip(a));

                                if (u && u->getOpcode() == UO_AddrOf) {
                                        if (const VarDecl *v = localOf(u)) {
                                                locals[v] = "scope";
                                        }
                                }
                        }
                }

                return true;
        }

        bool VisitReturnStmt(ReturnStmt *r)
        {
                if (!r->getRetValue()) {
                        return true;
                }

                // A struct returned whole: what its literal gives, or what was
                // stored in local v, goes to the caller's.
                const Expr *whole = strip(r->getRetValue());

                if (const auto *c = dyn_cast<CompoundLiteralExpr>(whole)) {
                        whole = c->getInitializer();
                }

                if (const auto *list = dyn_cast<InitListExpr>(whole)) {
                        initialized(list, "return", nullptr, "", r->getRetValue(),
                                    nullptr);
                } else if (const VarDecl *from = localStruct(whole)) {
                        copyOut(from, "return", nullptr, "");
                }

                std::string got = valueRegion(r->getRetValue());
                std::string said = instantiatedReturnRegion(fn, nullptr);

                if (got == "scope") {
                        if (!learning) {
                                check.diag(r->getBeginLoc(),
                                           "returns what a scratch scope holds, past "
                                           "the scope");
                        }
                } else if (!got.empty() && !said.empty() &&
                           !outlives(got, said)) {
                        if (!learning) {
                                check.diag(r->getBeginLoc(),
                                           "returns memory in %0, but says it is in %1")
                                        << show(got) << show(said);
                        }
                }

                return true;
        }

      private:
        clang::tidy::ClangTidyCheck &check;
        ASTContext &ctx;
        const FunctionDecl *fn; // the one walked
        Suggestions *suggestions; // when suggesting marks
        const Given &given; // what callers give, as learned
        Given *learn; // what calls here give, when learning
        bool learning; // quiet, then
        const std::set<const FunctionDecl *> &callable; // only from this file
        std::set<std::string> scratch; // arenas a scope is open on, as written
        std::map<const VarDecl *, std::string> locals;
        // Canonical object path for a local struct copied from another.
        std::map<const VarDecl *, std::string> aliases;
        // Locals that hold an arena in a field, as written.
        std::map<const VarDecl *, std::set<std::string>> carried;
        // The region each unmarked handle was last given, by object path.
        std::map<std::string, std::string> handles;

        // A store into a field of a local struct, by its path below the
        // struct (`.a` for `v.a.f`): checked where the struct is copied to.
        struct Pending {
                const FieldDecl *field;
                std::string path;
                std::string src; // as the check takes it
                std::string suggested; // as suggest takes it
                SourceLocation at;
        };

        std::map<const VarDecl *, std::vector<Pending>> pending;

        /// A local's object path, as objectKey has it.
        std::string ownKey(const VarDecl *v)
        {
                auto alias = aliases.find(v);

                return alias != aliases.end() ? alias->second : v->getName().str();
        }

        /// A local struct held by value, if `e` names one.
        static const VarDecl *localStruct(const Expr *e)
        {
                const auto *d = dyn_cast<DeclRefExpr>(strip(e));
                const auto *v = d ? dyn_cast<VarDecl>(d->getDecl()) : nullptr;

                return v && v->hasLocalStorage() && v->getType()->isRecordType()
                               ? v
                               : nullptr;
        }

        void pend(const VarDecl *v, const FieldDecl *f, const std::string &key,
                  const Expr *rhs, SourceLocation at)
        {
                std::string own = ownKey(v);

                if (key.rfind(own, 0) != 0) {
                        return;
                }

                pending[v].push_back({f, key.substr(own.size()), valueRegion(rhs),
                                      isArena(f->getType()) ? arenaRegion(rhs)
                                                            : valueRegion(rhs),
                                      at});
        }

        /// A region named for the object at `from`, `owned:v.arena`, named
        /// for where it was copied to.
        static std::string moved(const std::string &r, const std::string &from,
                                 const std::string &to)
        {
                if (r.rfind("either:", 0) == 0) {
                        std::string out;

                        for (const std::string &one : alternatives(r)) {
                                std::string m = moved(one, from, to);

                                out = out.empty() ? m : joined(out, m);
                        }

                        return out;
                }

                for (const char *prefix : {"owned:", "named:"}) {
                        std::string was = prefix + from + ".";

                        if (r.rfind(was, 0) == 0) {
                                return prefix + to + "." + r.substr(was.size());
                        }
                }

                return r;
        }

        /// Local struct `from` copied into local struct `to`, at `key`
        /// within it: what waits in `from` waits there too.
        void copyInto(const VarDecl *from, const VarDecl *to,
                      const std::string &key)
        {
                auto it = pending.find(from);

                if (it == pending.end()) {
                        return;
                }

                std::vector<Pending> copies = it->second;
                std::string own = ownKey(from);
                std::string inside = key.substr(std::min(ownKey(to).size(), key.size()));

                for (Pending p : copies) {
                        p.path = inside + p.path;
                        p.src = moved(p.src, own, key);
                        p.suggested = moved(p.suggested, own, key);
                        pending[to].push_back(p);
                }
        }

        /// Local struct `from` copied to the object at `to`, reached through
        /// `base`, held in `holder`: each store that waits in it, there.
        void copyOut(const VarDecl *from, const std::string &to,
                     const Expr *base, const std::string &holder)
        {
                auto it = pending.find(from);

                if (it == pending.end()) {
                        return;
                }

                std::string own = ownKey(from);

                for (const Pending &p : it->second) {
                        const FieldDecl *f = p.field;
                        std::string key = to + p.path;

                        if (suggestions && !annotated(f) &&
                            isPointerish(f->getType()) &&
                            !isArenaValue(f->getType())) {
                                suggest(f, key, holder,
                                        moved(p.suggested, own, to), p.at);
                        }

                        std::string src = moved(p.src, own, to);

                        if (!src.empty() && markOf(f).kind != Mark::Region) {
                                stored(p.at, f, key,
                                       fieldRegion(f, key,
                                                   p.path.empty() ? base : nullptr),
                                       src);
                        }
                }
        }

        static std::map<const VarDecl *, std::string> joinedLocals(
                const std::map<const VarDecl *, std::string> &a,
                const std::map<const VarDecl *, std::string> &b)
        {
                std::map<const VarDecl *, std::string> out;
                std::set<const VarDecl *> variables;

                for (const auto &item : a) {
                        variables.insert(item.first);
                }

                for (const auto &item : b) {
                        variables.insert(item.first);
                }

                for (const VarDecl *v : variables) {
                        auto ai = a.find(v);
                        auto bi = b.find(v);
                        std::string ar = ai == a.end() ? "" : ai->second;
                        std::string br = bi == b.end() ? "" : bi->second;

                        out[v] = joined(ar, br);
                }

                return out;
        }

        /// A scope opens on a region's arena only if nothing is kept there:
        /// closing it takes back all that was pushed since, by anyone.
        void scopeOn(const Expr *arena, SourceLocation at)
        {
                std::string r = arenaRegion(arena);

                if (r.empty() || r == "scratch" || r == "scope") {
                        return;
                }

                if (const FieldDecl *kept = keptIn(ctx, r)) {
                        if (!learning) {
                                check.diag(at,
                                           "a scratch scope on %0, where '%1.%2' is "
                                           "kept: closing it takes back what a call "
                                           "inside added there")
                                        << show(r) << recordName(kept->getParent())
                                        << kept->getName();
                        }
                }
        }

        void madeIn(const CallExpr *call, const FieldDecl *field,
                    const Expr *arena, const MemberExpr *member = nullptr)
        {
                if (!field) {
                        return;
                }

                std::string want = member ? memberRegion(member)
                                          : regionOf(field);
                std::string got = arenaRegion(arena);

                if (!want.empty() && !got.empty() && want != got) {
                        if (!learning) {
                                check.diag(call->getBeginLoc(),
                                           "'%0' is marked as in %1, but is made in %2")
                                        << field->getName() << show(want) << show(got);
                        }
                }
        }

        std::string text(const Expr *e)
        {
                e = strip(e);

                return Lexer::getSourceText(
                               CharSourceRange::getTokenRange(
                                       e->getSourceRange()),
                               ctx.getSourceManager(), ctx.getLangOpts())
                        .str();
        }

        /// A spelling-independent path to an object. `p->pool`, `(*p).pool`
        /// and `inner.pool` after `inner = *p` all become `p.pool`.
        std::string objectKey(const Expr *e)
        {
                e = strip(e);

                if (const auto *u = dyn_cast<UnaryOperator>(e)) {
                        if (u->getOpcode() == UO_AddrOf ||
                            u->getOpcode() == UO_Deref) {
                                return objectKey(u->getSubExpr());
                        }
                }

                if (const auto *m = dyn_cast<MemberExpr>(e)) {
                        return objectKey(m->getBase()) + "." +
                               m->getMemberNameInfo().getAsString();
                }

                if (const auto *d = dyn_cast<DeclRefExpr>(e)) {
                        const auto *v = dyn_cast<VarDecl>(d->getDecl());
                        auto alias = v ? aliases.find(v) : aliases.end();

                        if (alias != aliases.end()) {
                                return alias->second;
                        }

                        return d->getNameInfo().getAsString();
                }

                return text(e);
        }

        static std::string show(const std::string &r)
        {
                if (r.rfind("either:", 0) == 0) {
                        std::string out = "one of [";
                        bool first = true;

                        for (const std::string &one : alternatives(r)) {
                                if (!first) {
                                        out += ", ";
                                }

                                out += show(one);
                                first = false;
                        }

                        return out + "]";
                }

                if (r.rfind("owned:", 0) == 0) {
                        return "the region '" + r.substr(6) + "' owns";
                }

                if (r.rfind("named:", 0) == 0) {
                        return "the region '" + r.substr(6) + "' names";
                }

                // `from:caller:region`
                if (r.rfind("from:", 0) == 0) {
                        size_t at = r.find(':', 5);

                        return show(r.substr(at + 1)) + " in '" +
                               r.substr(5, at - 5) + "'";
                }

                return "the " + r + "'s region";
        }

        /// The region denoted by this particular member access. For a
        /// struct's own EVE_REGION field the base expression is part of the
        /// identity: two objects of one type still own different regions.
        /// The region handle `h` of the object at `key` names: as its mark
        /// says, or as it was last given here, or its own.
        std::string handleRegion(const FieldDecl *h, const std::string &key,
                                 const Expr *base)
        {
                if (markOf(h).kind != Mark::None) {
                        return fieldRegion(h, key, base);
                }

                std::string path = key + "." + h->getName().str();
                auto it = handles.find(path);

                return it != handles.end() ? it->second : "named:" + path;
        }

        std::string memberRegion(const MemberExpr *m)
        {
                const auto *f = dyn_cast<FieldDecl>(m->getMemberDecl());

                if (!f) {
                        return "";
                }

                return fieldRegion(f, objectKey(m->getBase()), m->getBase());
        }

        /// The same for field `f` of the object at `key`, reached through
        /// `base` when an expression reaches it: an initializer's fields.
        std::string fieldRegion(const FieldDecl *f, const std::string &key,
                                const Expr *base)
        {
                Mark mark = markOf(f);

                if (mark.kind == Mark::Host) {
                        return "host";
                }

                if (mark.kind == Mark::Region) {
                        std::string fixed = regionField(f);

                        if (fixed == "context" || fixed == "commit" ||
                            fixed == "tick") {
                                return fixed;
                        }

                        return "owned:" + key + "." + f->getName().str();
                }

                if (mark.kind != Mark::In) {
                        return "";
                }

                if (mark.name == "owner") {
                        return base ? valueRegion(base) : "";
                }

                if (mark.name.find('.') == std::string::npos &&
                    ownsRegionNamed(f->getParent(), mark.name)) {
                        return "owned:" + key + "." + mark.name;
                }

                // `T *items IN(arena)` beside `Arena *arena`.
                const FieldDecl *h = handleNamed(f->getParent(), mark.name);

                if (h && h != f) {
                        return handleRegion(h, key, base);
                }

                // A record kept in another object's region carries that
                // region with it. For example a fold group reached through
                // `f->groups` is in `f->arena`, so its
                // EVE_IN(eve_folds.arena) members are there too.
                if (mark.name.find('.') != std::string::npos) {
                        std::string holder = base ? valueRegion(base) : "";

                        if (!holder.empty()) {
                                return holder;
                        }

                        return instantiateRegion(
                                resolve(f->getParent(), mark.name), fn,
                                nullptr);
                }

                return instantiateRegion(resolve(f->getParent(), mark.name),
                                         fn, nullptr);
        }

        /// Turn a nominal return mark such as
        /// EVE_IN(eve_memory_chunks.arena) into the particular parameter's
        /// region at this definition or call site.
        std::string instantiateRegion(const std::string &raw,
                                      const FunctionDecl *fd,
                                      const CallExpr *call)
        {
                if (raw.rfind("owned:", 0) != 0) {
                        for (unsigned i = 0; i < fd->getNumParams(); i++) {
                                const ParmVarDecl *p = fd->getParamDecl(i);

                                if (p->getName() == raw &&
                                    isArena(p->getType())) {
                                        return call && i < call->getNumArgs()
                                                       ? arenaRegion(
                                                                 call->getArg(i))
                                                       : "param:" + raw;
                                }
                        }

                        return raw;
                }

                StringRef named(raw);
                named.consume_front("owned:");
                auto parts = named.split('.');

                if (parts.second.empty()) {
                        return raw;
                }

                for (unsigned i = 0; i < fd->getNumParams(); i++) {
                        const ParmVarDecl *p = fd->getParamDecl(i);
                        QualType t = p->getType().getCanonicalType();

                        if (!t->isPointerType()) {
                                continue;
                        }

                        const auto *rt =
                                t->getPointeeType()->getAs<RecordType>();

                        if (!rt || rt->getDecl()->getName() != parts.first) {
                                continue;
                        }

                        const Expr *owner = call && i < call->getNumArgs()
                                                    ? call->getArg(i)
                                                    : nullptr;
                        std::string base = owner ? objectKey(owner)
                                                 : p->getName().str();

                        return "owned:" + base + "." + parts.second.str();
                }

                // The owner can be reached through a parameter too: parser
                // helpers say pool.arena, and a parser has `pool`.
                for (unsigned i = 0; i < fd->getNumParams(); i++) {
                        const ParmVarDecl *p = fd->getParamDecl(i);
                        QualType t = p->getType().getCanonicalType();

                        if (!t->isPointerType()) {
                                continue;
                        }

                        const auto *rt =
                                t->getPointeeType()->getAs<RecordType>();

                        if (!rt) {
                                continue;
                        }

                        for (const FieldDecl *field : rt->getDecl()->fields()) {
                                QualType ft = field->getType().getCanonicalType();

                                if (!ft->isPointerType()) {
                                        continue;
                                }

                                const auto *owner =
                                        ft->getPointeeType()->getAs<RecordType>();

                                if (!owner || owner->getDecl()->getName() !=
                                                      parts.first) {
                                        continue;
                                }

                                const Expr *actual =
                                        call && i < call->getNumArgs()
                                                ? call->getArg(i)
                                                : nullptr;
                                std::string base =
                                        actual ? objectKey(actual)
                                               : p->getName().str();

                                return "owned:" + base + "." +
                                       field->getName().str() + "." +
                                       parts.second.str();
                        }
                }

                return raw;
        }

        /// A region as a caller says it, `owned:pk.arena`, as callee `def`
        /// does: `owned:@0.arena` for `&pk` given as its first parameter,
        /// whatever a declaration names it. One it cannot say is the
        /// caller's own.
        std::string calleeTerms(const std::string &r, const FunctionDecl *def,
                                const CallExpr *call)
        {
                if (r.rfind("either:", 0) == 0) {
                        std::string out;

                        for (const std::string &one : alternatives(r)) {
                                std::string t = calleeTerms(one, def, call);

                                out = out.empty() ? t : joined(out, t);
                        }

                        return out;
                }

                if (r == "context" || r == "host" || r == "null" ||
                    r == "tick" || r == "commit") {
                        return r;
                }

                for (const char *prefix : {"owned:", "named:"}) {
                        if (r.rfind(prefix, 0) != 0) {
                                continue;
                        }

                        std::string path = r.substr(6);
                        std::string best;
                        unsigned at = 0;

                        for (unsigned j = 0; j < call->getNumArgs() &&
                                             j < def->getNumParams();
                             j++) {
                                if (!def->getParamDecl(j)
                                             ->getType()
                                             ->isPointerType()) {
                                        continue;
                                }

                                std::string key = objectKey(call->getArg(j));

                                if (path.rfind(key + ".", 0) == 0 &&
                                    key.size() > best.size()) {
                                        best = key;
                                        at = j;
                                }
                        }

                        if (!best.empty()) {
                                return std::string(prefix) + "@" + std::to_string(at) +
                                       path.substr(best.size());
                        }
                }

                return "from:" + fn->getNameAsString() + ":" + r;
        }

        /// What the callers of the function walked give parameter `p`,
        /// `@n` its parameter n by name.
        std::string givenTo(const ParmVarDecl *p)
        {
                auto it = given.find(std::make_pair(fn->getCanonicalDecl(),
                                                    p->getFunctionScopeIndex()));

                if (it == given.end()) {
                        return "";
                }

                const std::string &r = it->second;
                std::string out;

                for (size_t i = 0; i < r.size(); i++) {
                        if (r[i] != '@') {
                                out += r[i];
                                continue;
                        }

                        unsigned n = 0;

                        while (i + 1 < r.size() && std::isdigit((unsigned char)r[i + 1])) {
                                n = n * 10 + (r[++i] - '0');
                        }

                        out += n < fn->getNumParams()
                                       ? fn->getParamDecl(n)->getName().str()
                                       : "?";
                }

                return out;
        }

        std::string instantiatedReturnRegion(const FunctionDecl *fd,
                                             const CallExpr *call)
        {
                return instantiateRegion(returnRegion(fd), fd, call);
        }

        std::string instantiatedParamRegion(const FunctionDecl *fd,
                                            unsigned index,
                                            const CallExpr *call)
        {
                if (index >= fd->getNumParams()) {
                        return "";
                }

                return instantiateRegion(paramRegion(fd->getParamDecl(index)),
                                         fd, call);
        }

        /// The region an arena expression names.
        std::string arenaRegion(const Expr *e)
        {
                if (scratch.count(text(e))) {
                        return "scope";
                }

                if (const MemberExpr *m = memberOf(e)) {
                        std::string r = memberRegion(m);

                        if (!r.empty()) {
                                return r;
                        }

                        const auto *h = dyn_cast<FieldDecl>(m->getMemberDecl());

                        if (h && isArena(h->getType()) &&
                            markOf(h).kind == Mark::None) {
                                return handleRegion(h, objectKey(m->getBase()),
                                                    m->getBase());
                        }
                }

                if (const FieldDecl *f = fieldOf(e)) {
                        return regionOf(f);
                }

                if (const VarDecl *v = localOf(e)) {
                        auto it = locals.find(v);

                        if (it != locals.end()) {
                                return it->second;
                        }

                        if (const auto *p = dyn_cast<ParmVarDecl>(v)) {
                                std::string r = instantiatedParamRegion(
                                        fn, p->getFunctionScopeIndex(),
                                        nullptr);

                                if (r.empty()) {
                                        r = givenTo(p);
                                }

                                return !r.empty() ? r
                                                  : "param:" +
                                                            p->getName().str();
                        }

                        std::string r = declaredRegion(v);

                        if (!r.empty()) {
                                return r;
                        }

                        if (isArenaValue(v->getType())) {
                                return "local:" + v->getName().str();
                        }

                        return "";
                }

                if (const auto *call = dyn_cast<CallExpr>(strip(e))) {
                        const FunctionDecl *fd = call->getDirectCallee();

                        if (fd && fd->getName() == vocab.contextArena) {
                                return "context";
                        }
                }

                return "";
        }

        /// Where a value points, as far as can be seen here.
        std::string valueRegion(const Expr *e)
        {
                e = strip(e);

                if (e->isNullPointerConstant(
                            ctx, Expr::NPC_ValueDependentIsNull)) {
                        return "null";
                }

                // The context is the context's region, wherever it is held.
                if (isContext(e->getType())) {
                        return "context";
                }

                // `a = b = c` is `c`.
                if (const auto *b = dyn_cast<BinaryOperator>(e)) {
                        if (b->getOpcode() == BO_Assign) {
                                return valueRegion(b->getRHS());
                        }
                }

                if (const auto *call = dyn_cast<CallExpr>(e)) {
                        const FunctionDecl *fd = call->getDirectCallee();

                        if (!fd) {
                                return "";
                        }

                        // A function that says where what it returns is.
                        std::string said = instantiatedReturnRegion(fd, call);

                        if (!said.empty() || call->getNumArgs() == 0) {
                                return said;
                        }

                        StringRef n = fd->getName();

                        if (n.starts_with(vocab.pushPrefix)) {
                                return arenaRegion(call->getArg(0));
                        }

                        bool element = false;

                        for (const std::string &prefix : vocab.elementPrefixes) {
                                element = element || n.starts_with(prefix);
                        }

                        if (element) {
                                const Expr *arg = call->getArg(0);
                                const MemberExpr *m = memberOf(arg);
                                const FieldDecl *f = fieldOf(arg);

                                return m ? memberRegion(m)
                                         : (f ? regionOf(f) : "");
                        }

                        // A helper handed one arena, or one pool, returns
                        // memory from there: `copy_values(arena, ...)`,
                        // `eve_pool_take(&s->pool, n)`.
                        if (!fd->getReturnType()->isPointerType()) {
                                return "";
                        }

                        std::string from;
                        int sources = 0;

                        for (const Expr *a : call->arguments()) {
                                if (isArena(a->getType())) {
                                        from = arenaRegion(a);
                                        sources++;
                                } else if (isPool(a->getType())) {
                                        const MemberExpr *m = memberOf(a);
                                        const FieldDecl *f = fieldOf(a);

                                        from = m ? memberRegion(m)
                                                 : (f ? regionOf(f) : "");
                                        sources++;
                                }
                        }

                        return sources == 1 ? from : "";
                }

                if (const auto *u = dyn_cast<UnaryOperator>(e)) {
                        const Expr *sub = strip(u->getSubExpr());

                        // `&p[i]` is where `p` points; `&x->f` is in `x`,
                        // wherever that is, not where `f` points.
                        if (u->getOpcode() == UO_AddrOf) {
                                if (const auto *a =
                                            dyn_cast<ArraySubscriptExpr>(sub)) {
                                        return valueRegion(a->getBase());
                                }

                                // Inside the context itself: `&eve->a.b`.
                                const auto *m = dyn_cast<MemberExpr>(sub);

                                while (m && !m->isArrow()) {
                                        m = dyn_cast<MemberExpr>(
                                                strip(m->getBase()));
                                }

                                if (!m) {
                                        return "";
                                }

                                if (isContext(m->getBase()->getType())) {
                                        return "context";
                                }

                                return valueRegion(m->getBase());
                        }

                        // `*p`: a copy of what is there, not a pointer to it.
                        if (u->getOpcode() == UO_Deref) {
                                return "";
                        }
                }

                // `p[i]` is a copy too - but of an array field marked with
                // where its pointers point, `p->values[i]`, the mark is the
                // element's.
                if (const auto *a = dyn_cast<ArraySubscriptExpr>(e)) {
                        const auto *m =
                                dyn_cast<MemberExpr>(strip(a->getBase()));
                        const auto *f =
                                m ? dyn_cast<FieldDecl>(m->getMemberDecl())
                                  : nullptr;

                        if (f && f->getType()->isArrayType() &&
                            markOf(f).kind != Mark::None &&
                            isPointerish(e->getType())) {
                                return memberRegion(m);
                        }

                        return "";
                }

                if (const auto *b = dyn_cast<BinaryOperator>(e)) {
                        if (b->isAdditiveOp()) {
                                return valueRegion(b->getLHS());
                        }
                }

                if (const auto *c = dyn_cast<ConditionalOperator>(e)) {
                        std::string t = valueRegion(c->getTrueExpr());
                        std::string f = valueRegion(c->getFalseExpr());

                        return joined(t, f);
                }

                if (const MemberExpr *m = memberOf(e)) {
                        const auto *f = dyn_cast<FieldDecl>(m->getMemberDecl());

                        if (!f) {
                                return "";
                        }

                        // An array is inline storage, so a decayed pointer to
                        // it has the provenance of the containing object.
                        if (f->getType()->isArrayType() &&
                            markOf(f).kind == Mark::None) {
                                return valueRegion(m->getBase());
                        }

                        if (!isPointerish(f->getType())) {
                                return "";
                        }

                        return memberRegion(m);
                }

                if (const FieldDecl *f = fieldOf(e)) {
                        if (!isPointerish(f->getType())) {
                                return "";
                        }

                        return regionOf(f);
                }

                if (const VarDecl *v = localOf(e)) {
                        auto it = locals.find(v);

                        if (it != locals.end()) {
                                return it->second;
                        }

                        const auto *p = dyn_cast<ParmVarDecl>(v);

                        if (!p) {
                                return "";
                        }

                        std::string r = instantiatedParamRegion(
                                fn, p->getFunctionScopeIndex(), nullptr);

                        return !r.empty() ? r : givenTo(p);
                }

                return "";
        }

        /// Where the object holding a member is: `p` in `p->a.b`.
        std::string holderRegion(const MemberExpr *m)
        {
                const Expr *b = m->getBase();
                bool arrow = m->isArrow();

                while (!arrow) {
                        const auto *up = dyn_cast<MemberExpr>(strip(b));

                        if (!up) {
                                return "";
                        }

                        arrow = up->isArrow();
                        b = up->getBase();
                }

                return valueRegion(b);
        }

        /// What an initializer gives the fields of the object at `key`: a
        /// store into each. `base` reaches the object, `holder` is where it
        /// is held, `lhs` is what it is assigned to - or, for local struct
        /// `into`, none: its stores wait there.
        void initialized(const InitListExpr *list, const std::string &key,
                         const Expr *base, const std::string &holder,
                         const Expr *lhs, const VarDecl *into)
        {
                if (!list->isSemanticForm()) {
                        list = list->getSemanticForm();
                }

                const RecordDecl *r = list ? list->getType()->getAsRecordDecl()
                                           : nullptr;

                if (!r) {
                        return;
                }

                unsigned i = 0;

                for (const FieldDecl *f : r->fields()) {
                        if (r->isUnion()) {
                                f = list->getInitializedFieldInUnion();
                        }

                        if (!f || i >= list->getNumInits()) {
                                break;
                        }

                        if (f->isUnnamedBitField()) {
                                continue;
                        }

                        const Expr *e = list->getInit(i++);

                        if (!e || isa<ImplicitValueInitExpr>(e)) {
                                continue;
                        }

                        const Expr *inner = strip(e);

                        if (const auto *c = dyn_cast<CompoundLiteralExpr>(inner)) {
                                inner = c->getInitializer();
                        }

                        if (const auto *sub = dyn_cast<InitListExpr>(inner)) {
                                initialized(sub, key + "." + f->getName().str(),
                                            nullptr, holder, lhs, into);
                        } else {
                                if (suggestions && !annotated(f) &&
                                    isPointerish(f->getType()) &&
                                    !isArenaValue(f->getType())) {
                                        suggest(f, key, holder,
                                                isArena(f->getType())
                                                        ? arenaRegion(e)
                                                        : valueRegion(e),
                                                e->getBeginLoc());
                                }

                                // An arena given as the struct's own: from here
                                // on it is that region, and one held by value
                                // takes what was pushed on it along.
                                const VarDecl *given = localOf(e);

                                if (given &&
                                    (isArena(given->getType()) ||
                                     isArenaValue(given->getType())) &&
                                    markOf(f).kind == Mark::Region) {
                                        std::string to = fieldRegion(f, key, base);

                                        if (isArenaValue(given->getType())) {
                                                std::string from =
                                                        "local:" +
                                                        given->getName().str();

                                                for (auto &l : locals) {
                                                        if (l.second == from) {
                                                                l.second = to;
                                                        }
                                                }
                                        }

                                        locals[given] = to;
                                }

                                if (!lhs && into &&
                                    markOf(f).kind != Mark::Region) {
                                        pend(into, f, key, e, e->getBeginLoc());
                                }

                                if (isArena(f->getType()) &&
                                    markOf(f).kind == Mark::None) {
                                        handles[key + "." + f->getName().str()] =
                                                arenaRegion(e);
                                }

                                std::string src = valueRegion(e);
                                Mark mark = markOf(f);

                                if (lhs && !src.empty() &&
                                    mark.kind != Mark::Region) {
                                        stored(e->getBeginLoc(), f, key,
                                               fieldRegion(f, key, base), src);
                                }

                                if (lhs && src.empty() &&
                                    isPointerish(f->getType()) &&
                                    mark.kind == Mark::In &&
                                    mark.name != "owner") {
                                        if (!learning) {
                                                check.diag(e->getBeginLoc(),
                                                           "cannot place memory stored "
                                                           "in '%0' from %1")
                                                        << f->getName()
                                                        << inner->getStmtClassName();
                                        }
                                }

                                if (lhs && mark.kind == Mark::None) {
                                        handedOut(e->getBeginLoc(), lhs, src);
                                }
                        }

                        if (r->isUnion()) {
                                break;
                        }
                }
        }

        /// What a store into an unmarked field says its mark would be: its
        /// struct's own region, its holder's, the host's - or a region no
        /// mark of its struct names.
        /// `src` is where the store's value points; for an arena handle,
        /// the region it names.
        void suggest(const FieldDecl *f, const std::string &key,
                     const std::string &holder, const std::string &src,
                     SourceLocation at)
        {
                if (src.empty() || src == "null") {
                        return;
                }

                std::string kind;
                std::string self = "owned:" + key + ".";

                std::string via;

                for (const FieldDecl *g : f->getParent()->fields()) {
                        if (g != f && isArena(g->getType()) &&
                            markOf(g).kind != Mark::Region &&
                            src == handleRegion(g, key, nullptr)) {
                                via = g->getName().str();
                                break;
                        }
                }

                if (src.rfind(self, 0) == 0 &&
                    ownsRegionNamed(f->getParent(), src.substr(self.size()))) {
                        kind = "in:" + src.substr(self.size());
                } else if (!via.empty()) {
                        kind = "via:" + via;
                } else if (!holder.empty() && src == holder) {
                        kind = "in:owner";
                } else if (src == "host") {
                        kind = "host";
                } else if (holder.empty()) {
                        // Not its own region; its holder's, maybe.
                        kind = "loose:" + show(src);
                } else {
                        kind = "other:" + show(src);
                }

                const SourceManager &sm = ctx.getSourceManager();
                SourceLocation spelled = sm.getSpellingLoc(f->getLocation());
                std::string where = pathOf(sm, spelled) + ":" +
                                  std::to_string(sm.getSpellingLineNumber(spelled)) +
                                  ":" +
                                  std::to_string(sm.getSpellingColumnNumber(spelled));
                FieldSuggestions &s = (*suggestions)[where];

                if (!s.field) {
                        s.field = f;
                }

                s.stores.push_back({kind, at});
        }

        void stored(SourceLocation at, const FieldDecl *f,
                    const std::string &key, const std::string &dst,
                    const std::string &src)
        {
                if (dst.empty() || dst == "host" || outlives(src, dst)) {
                        return;
                }

                // Into a region its own struct owns: it goes with the struct.
                std::string self = "owned:" + key + ".";

                if (src.rfind(self, 0) == 0 &&
                    ownsRegionNamed(f->getParent(), src.substr(self.size()))) {
                        return;
                }

                if (!learning) {
                        check.diag(at,
                                   "'%0' is in %1, but is given memory in %2, which "
                                   "goes first")
                                << f->getName() << show(dst) << show(src);
                }
        }

        /// Through a pointer handed in - `*out = ...`, `out->x = ...` -
        /// nothing of a scratch scope goes.
        void handedOut(SourceLocation at, const Expr *lhs,
                       const std::string &src)
        {
                if (src != "scope") {
                        return;
                }

                const DeclRefExpr *base = baseOf(lhs);
                const auto *p =
                        base ? dyn_cast<ParmVarDecl>(base->getDecl()) : nullptr;

                if (p) {
                        if (!learning) {
                                check.diag(at,
                                           "hands what a scratch scope holds out "
                                           "through '%0', past the scope")
                                        << p->getName();
                        }
                }
        }
};

/// A spelling path in one form, for comparing clang's paths with the root
/// CMake handed the check. Windows' filesystem is case-insensitive.
std::string normalizedPath(StringRef path)
{
        std::string out = path.str();

        std::replace(out.begin(), out.end(), '\\', '/');

#ifdef _WIN32
        std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
                return (char)std::tolower(c);
        });
#endif

        while (out.size() > 1 && out.back() == '/') {
                out.pop_back();
        }

        return out;
}

bool within(StringRef path, StringRef root)
{
        return path == root ||
               (path.starts_with(root) && path.size() > root.size() &&
                path[root.size()] == '/');
}

bool inProject(const SourceManager &sm, SourceLocation loc,
               const std::string &projectRoot)
{
        std::string file = normalizedPath(
                sm.getFilename(sm.getSpellingLoc(loc)));

        if (projectRoot.empty() || !within(file, projectRoot)) {
                return false;
        }

        // Vendored sources are beneath the checkout but are not the project's code.
        std::string thirdParty = projectRoot + "/" + vocab.vendor;

        return !within(file, thirdParty);
}

} // namespace

RegionCheck::RegionCheck(StringRef name, clang::tidy::ClangTidyContext *context)
        : ClangTidyCheck(name, context),
          projectRoot(normalizedPath(Options.get("ProjectRoot", ""))),
          suggest(Options.get("Suggest", false)),
          inMark(Options.get("InMark", "NG_IN({})").str()),
          hostMark(Options.get("HostMark", "NG_HOST").str()),
          suggestionsDirectory(Options.get("SuggestionsDirectory", "").str()),
          givenDirectory(Options.get("GivenDirectory", "").str()),
          learnedDirectory(Options.get("LearnedDirectory", givenDirectory).str()),
          learnOnly(Options.get("LearnOnly", false))
{
        readVocabulary(Options);

        if (projectRoot.empty()) {
                configurationDiag("ProjectRoot must name the checkout to check");
        }
}

void
RegionCheck::storeOptions(clang::tidy::ClangTidyOptions::OptionMap &options)
{
        Options.store(options, "ProjectRoot", projectRoot);
        Options.store(options, "Suggest", suggest);
        Options.store(options, "InMark", inMark);
        Options.store(options, "HostMark", hostMark);
        Options.store(options, "SuggestionsDirectory", suggestionsDirectory);
        Options.store(options, "GivenDirectory", givenDirectory);
        Options.store(options, "LearnedDirectory", learnedDirectory);
        Options.store(options, "LearnOnly", learnOnly);
        storeVocabulary(Options, options);
}

void RegionCheck::registerMatchers(MatchFinder *finder)
{
        finder->addMatcher(functionDecl(isDefinition()).bind("fn"), this);
}

void RegionCheck::check(const MatchFinder::MatchResult &result)
{
        const auto *fn = result.Nodes.getNodeAs<FunctionDecl>("fn");

        if (!fn || !fn->hasBody() ||
            !inProject(*result.SourceManager, fn->getLocation(), projectRoot)) {
                return;
        }

        sm = result.SourceManager;
        langOpts = result.Context->getLangOpts();
        astContext = result.Context;
        functions.push_back(fn);
}

namespace {

std::string described(const std::string &kind)
{
        if (kind == "in:owner") {
                return "wherever its holder is";
        }

        if (kind.rfind("in:", 0) == 0) {
                return "its struct's own region '" + kind.substr(3) + "'";
        }

        if (kind == "host") {
                return "memory lent from outside";
        }

        if (kind.rfind("via:", 0) == 0) {
                return "the arena its '" + kind.substr(4) + "' points to";
        }

        if (kind.rfind("loose:", 0) == 0) {
                return kind.substr(6) + ", held where the checker cannot tell";
        }

        return kind.substr(6); // other:
}

/// What a field's stores come to.
struct Verdict {
        enum Kind { Nothing, Disagree, NoMark, Mark } kind = Nothing;
        std::string message;
        std::string mark; // to give it
};

Verdict verdictOf(const std::set<std::string> &stored, const std::string &record,
                  const std::string &field, bool handle,
                  const std::string &inMark, const std::string &hostMark,
                  bool unmarkedIsOwner)
{
        Verdict v;
        std::set<std::string> kinds = stored;
        std::set<std::string> firm;

        for (const std::string &k : kinds) {
                if (k.rfind("loose:", 0) != 0) {
                        firm.insert(k);
                }
        }

        // Loose stores alone say nothing; with its holder's they agree.
        if (firm.empty()) {
                return v;
        }

        if (firm.size() == 1 && *firm.begin() == "in:owner") {
                kinds = firm;
        }

        // A handle may name any region: given several, it stays so.
        if (kinds.size() > 1) {
                if (handle) {
                        return v;
                }

                std::string all;

                for (const std::string &k : kinds) {
                        all += (all.empty() ? "" : "; ") + described(k);
                }

                v.kind = Verdict::Disagree;
                v.message = "stores into '" + field + "' in '" + record +
                            "' do not agree where it points: " + all;
                return v;
        }

        const std::string &kind = *kinds.begin();
        std::string mark;

        if (kind.rfind("in:", 0) == 0 || kind.rfind("via:", 0) == 0) {
                mark = inMark;
                size_t at = mark.find("{}");

                if (at != std::string::npos) {
                        mark.replace(at, 2, kind.substr(kind.find(':') + 1));
                }
        } else if (kind == "host") {
                mark = hostMark;
        }

        if (mark.empty()) {
                if (handle) {
                        return v;
                }

                v.kind = Verdict::NoMark;
                v.message = "no mark of '" + record + "' says where '" + field +
                            "' points: it is given " + described(kind);
                return v;
        }

        // Unmarked is the holder's already.
        if (unmarkedIsOwner && kind == "in:owner") {
                return v;
        }

        v.kind = Verdict::Mark;
        v.mark = mark;
        v.message = "'" + field + "' in '" + record + "' points into " +
                    described(kind) + ": mark it " + mark;
        return v;
}

} // namespace

void RegionCheck::onEndOfTranslationUnit()
{
        // Functions only this file calls: static, their address not taken.
        struct Uses : RecursiveASTVisitor<Uses> {
                std::set<const DeclRefExpr *> called;
                std::set<const FunctionDecl *> escaped;

                bool VisitCallExpr(CallExpr *c)
                {
                        const Expr *callee = c->getCallee()->IgnoreParenImpCasts();

                        if (const auto *d = dyn_cast<DeclRefExpr>(callee)) {
                                called.insert(d);
                        }

                        return true;
                }

                bool VisitDeclRefExpr(DeclRefExpr *d)
                {
                        const auto *f = dyn_cast<FunctionDecl>(d->getDecl());

                        if (f && !called.count(d)) {
                                escaped.insert(f->getCanonicalDecl());
                        }

                        return true;
                }
        };

        std::set<const FunctionDecl *> callable;
        std::set<const FunctionDecl *> escaped;

        if (astContext) {
                Uses uses;

                uses.TraverseDecl(astContext->getTranslationUnitDecl());
                escaped = uses.escaped;

                for (const FunctionDecl *fn : functions) {
                        const FunctionDecl *c = fn->getCanonicalDecl();

                        if (c->getStorageClass() == SC_Static &&
                            !escaped.count(c)) {
                                callable.insert(c);
                        }
                }
        }

        // What other files' calls give this one's functions, as the files
        // of the last run wrote it: `G name index region`, "?" where a call
        // could not tell, and `E name` where its address is taken.
        Given seeds;

        if (!givenDirectory.empty() && astContext) {
                std::map<std::pair<std::string, unsigned>, std::string> merged;
                std::set<std::string> taken;
                std::error_code ec;

                for (llvm::sys::fs::directory_iterator it(givenDirectory, ec), end;
                     it != end && !ec; it.increment(ec)) {
                        if (!StringRef(it->path()).ends_with(".given")) {
                                continue;
                        }

                        auto buffer = llvm::MemoryBuffer::getFile(it->path());

                        if (!buffer) {
                                continue;
                        }

                        SmallVector<StringRef, 64> lines;

                        (*buffer)->getBuffer().split(lines, '\n', -1, false);

                        for (StringRef line : lines) {
                                SmallVector<StringRef, 4> c;
                                unsigned index = 0;

                                line.split(c, '\t');

                                if (c[0] == "E" && c.size() == 2) {
                                        taken.insert(c[1].str());
                                } else if (c[0] == "G" && c.size() == 4 &&
                                           !c[2].getAsInteger(10, index)) {
                                        auto key = std::make_pair(c[1].str(), index);
                                        auto at = merged.find(key);
                                        std::string r = c[3].str();

                                        if (at == merged.end()) {
                                                merged[key] = r;
                                        } else if (at->second != "?") {
                                                at->second = r == "?"
                                                                     ? r
                                                                     : joined(at->second,
                                                                              r);
                                        }
                                }
                        }
                }

                for (const FunctionDecl *fn : functions) {
                        const FunctionDecl *c = fn->getCanonicalDecl();
                        std::string name = fn->getNameAsString();

                        if (!c->isExternallyVisible() || escaped.count(c) ||
                            taken.count(name)) {
                                continue;
                        }

                        for (unsigned i = 0; i < fn->getNumParams(); i++) {
                                auto at = merged.find(std::make_pair(name, i));

                                if (at != merged.end() && at->second != "?") {
                                        seeds[std::make_pair(c, i)] = at->second;
                                }
                        }
                }
        }

        // What their callers give them, through calls of calls too: a static
        // function's callers are all here, an exported one's in the seeds.
        // What calls here give exported functions goes out for the others.
        Given given = seeds;
        Given outgoing;

        for (int round = 0;
             round < 4 && (!callable.empty() || !learnedDirectory.empty());
             round++) {
                Given learned;

                for (const FunctionDecl *fn : functions) {
                        Walk walk(*this, *astContext, fn, nullptr, given,
                                  &learned, callable);

                        walk.TraverseStmt(fn->getBody());
                }

                Given next = seeds;

                outgoing.clear();

                for (const auto &[key, r] : learned) {
                        if (!callable.count(key.first)) {
                                outgoing[key] = r;
                        } else if (r != "?") {
                                next[key] = r;
                        }
                }

                if (next == given) {
                        break;
                }

                given = std::move(next);
        }

        // Sorted: the maps are keyed by address, and a run that learns
        // nothing new must write what it read.
        if (!learnedDirectory.empty() && sm && astContext) {
                std::vector<std::string> lines;

                for (const auto &[key, r] : outgoing) {
                        const FunctionDecl *c = key.first;

                        if (c->isExternallyVisible() &&
                            inProject(*sm, c->getLocation(), projectRoot)) {
                                lines.push_back("G\t" + c->getNameAsString() + "\t" +
                                                std::to_string(key.second) + "\t" +
                                                r + "\n");
                        }
                }

                for (const FunctionDecl *c : escaped) {
                        if (c->isExternallyVisible() &&
                            inProject(*sm, c->getLocation(), projectRoot)) {
                                lines.push_back("E\t" + c->getNameAsString() + "\n");
                        }
                }

                std::sort(lines.begin(), lines.end());
                std::string out;

                for (const std::string &line : lines) {
                        out += line;
                }

                std::string unit =
                        pathOf(*sm, sm->getLocForStartOfFile(sm->getMainFileID()));
                std::string path =
                        learnedDirectory + "/" +
                        std::to_string(std::hash<std::string>{}(unit)) + ".given";
                std::error_code ec = llvm::sys::fs::create_directories(learnedDirectory);
                llvm::raw_fd_ostream file(path, ec);

                if (ec) {
                        llvm::errs() << "region-tidy: cannot write " << path << ": "
                                     << ec.message() << "\n";
                } else {
                        file << out;
                }
        }

        // Learning only: what this file gives is written, nothing reported.
        if (learnOnly) {
                functions.clear();
                astContext = nullptr;
                suggestions.clear();
                return;
        }

        for (const FunctionDecl *fn : functions) {
                Walk walk(*this, *astContext, fn,
                          suggest ? &suggestions : nullptr, given, nullptr,
                          callable);

                walk.TraverseStmt(fn->getBody());
        }

        functions.clear();
        astContext = nullptr;

        // Each field's stores: reported, or written for the merge.
        std::string written;

        for (const auto &item : suggestions) {
                const FieldSuggestions &s = item.second;
                const FieldDecl *f = s.field;
                bool handle = isArena(f->getType());

                // After the declarator, or after the name when the declarator
                // ends in a macro: within a macro's body, the definition.
                SourceLocation end = f->getSourceRange().getEnd();
                SourceLocation after =
                        !f->getLocation().isMacroID() && !end.isMacroID()
                                ? Lexer::getLocForEndOfToken(end, 0, *sm,
                                                             langOpts)
                                : Lexer::getLocForEndOfToken(
                                          sm->getSpellingLoc(f->getLocation()),
                                          0, *sm, langOpts);

                if (!suggestionsDirectory.empty()) {
                        SourceLocation fix = after.isValid()
                                                     ? sm->getSpellingLoc(after)
                                                     : SourceLocation();

                        written += "F\t" + item.first + "\t" +
                                   recordName(f->getParent()) + "\t" +
                                   f->getName().str() + "\t" +
                                   (handle ? "1" : "0") + "\t" +
                                   (fix.isValid() ? pathOf(*sm, fix) : "") +
                                   "\t" +
                                   (fix.isValid()
                                            ? std::to_string(sm->getFileOffset(fix))
                                            : "-1") +
                                   "\n";

                        for (const auto &store : s.stores) {
                                SourceLocation at = sm->getExpansionLoc(store.second);

                                written += "S\t" + item.first + "\t" +
                                           store.first + "\t" + pathOf(*sm, at) +
                                           ":" +
                                           std::to_string(
                                                   sm->getExpansionLineNumber(at)) +
                                           ":" +
                                           std::to_string(
                                                   sm->getExpansionColumnNumber(at)) +
                                           "\n";
                        }

                        continue;
                }

                std::set<std::string> kinds;

                for (const auto &store : s.stores) {
                        kinds.insert(store.first);
                }

                Verdict v = verdictOf(kinds, recordName(f->getParent()),
                                      f->getName().str(), handle, inMark,
                                      hostMark, vocab.unmarkedIsOwner);

                if (v.kind == Verdict::Mark) {
                        auto d = diag(f->getLocation(), "%0") << v.message;

                        if (after.isValid()) {
                                d << FixItHint::CreateInsertion(after,
                                                                " " + v.mark);
                        }
                } else if (v.kind != Verdict::Nothing) {
                        diag(f->getLocation(), "%0") << v.message;
                }

                if (v.kind == Verdict::Disagree) {
                        for (const auto &store : s.stores) {
                                diag(store.second, "%0 here",
                                     DiagnosticIDs::Note)
                                        << described(store.first);
                        }
                }
        }

        // One file in the directory for each translation unit, named for it.
        if (!suggestionsDirectory.empty() && sm) {
                std::string unit =
                        pathOf(*sm, sm->getLocForStartOfFile(sm->getMainFileID()));
                std::string path =
                        suggestionsDirectory + "/" +
                        std::to_string(std::hash<std::string>{}(unit)) + ".tsv";
                std::error_code ec =
                        llvm::sys::fs::create_directories(suggestionsDirectory);
                llvm::raw_fd_ostream out(path, ec);

                if (ec) {
                        llvm::errs() << "region-tidy: cannot write " << path
                                     << ": " << ec.message() << "\n";
                } else {
                        out << "O\t" << inMark << "\t" << hostMark << "\t"
                            << (vocab.unmarkedIsOwner ? "1" : "0") << "\n"
                            << written;
                }
        }

        suggestions.clear();
}

UnmarkedCheck::UnmarkedCheck(StringRef name,
                             clang::tidy::ClangTidyContext *context)
        : ClangTidyCheck(name, context),
          projectRoot(normalizedPath(Options.get("ProjectRoot", "")))
{
        readVocabulary(Options);

        if (projectRoot.empty()) {
                configurationDiag("ProjectRoot must name the checkout to check");
        }
}

void
UnmarkedCheck::storeOptions(clang::tidy::ClangTidyOptions::OptionMap &options)
{
        Options.store(options, "ProjectRoot", projectRoot);
        storeVocabulary(Options, options);
}

void UnmarkedCheck::registerMatchers(MatchFinder *finder)
{
        finder->addMatcher(fieldDecl().bind("field"), this);
}

void UnmarkedCheck::check(const MatchFinder::MatchResult &result)
{
        const auto *f = result.Nodes.getNodeAs<FieldDecl>("field");
        const SourceManager &sm = *result.SourceManager;

        if (!f || !inProject(sm, f->getLocation(), projectRoot) ||
            !isPointerish(f->getType()) || markOf(f).kind != Mark::None) {
                return;
        }

        // Where unmarked is the holder's, an unmarked arena handle names
        // whichever region it is given.
        if (vocab.unmarkedIsOwner && isArena(f->getType())) {
                return;
        }

        // A handle of the system's or a library's - `FILE *`, `MDB_env *` -
        // is that one's to keep, not memory in any region here.
        QualType t = f->getType().getCanonicalType();

        if (t->isPointerType()) {
                if (const auto *rt = t->getPointeeType()->getAs<RecordType>()) {
                        if (!inProject(sm, rt->getDecl()->getLocation(),
                                       projectRoot)) {
                                return;
                        }
                }
        }

        // Each field once, however many files include its header.
        SourceLocation loc = sm.getSpellingLoc(f->getLocation());
        std::string key = sm.getFilename(loc).str() + ":" +
                          std::to_string(sm.getSpellingLineNumber(loc));

        if (!seen.insert(key).second) {
                return;
        }

        diag(f->getLocation(), "'%0' in '%1' does not say where it points")
                << f->getName() << recordName(f->getParent());
}

int mergeSuggestions(const std::string &dir, const std::string &fixes)
{
        struct Field {
                std::string record, name, fixFile;
                long long fixOffset = -1;
                bool handle = false;
                std::set<std::pair<std::string, std::string>> stores;
        };

        std::map<std::string, Field> fields;
        std::string inMark = "NG_IN({})";
        std::string hostMark = "NG_HOST";
        bool unmarkedIsOwner = false;
        std::error_code ec;

        for (llvm::sys::fs::directory_iterator it(dir, ec), end;
             it != end && !ec; it.increment(ec)) {
                if (!StringRef(it->path()).ends_with(".tsv")) {
                        continue;
                }

                auto buffer = llvm::MemoryBuffer::getFile(it->path());

                if (!buffer) {
                        continue;
                }

                SmallVector<StringRef, 64> lines;

                (*buffer)->getBuffer().split(lines, '\n', -1, false);

                for (StringRef line : lines) {
                        SmallVector<StringRef, 8> c;

                        line.split(c, '\t');

                        if (c[0] == "O" && c.size() == 4) {
                                inMark = c[1].str();
                                hostMark = c[2].str();
                                unmarkedIsOwner = c[3] == "1";
                        } else if (c[0] == "F" && c.size() == 7) {
                                Field &f = fields[c[1].str()];

                                f.record = c[2].str();
                                f.name = c[3].str();
                                f.handle = c[4] == "1";

                                if (!c[5].empty()) {
                                        f.fixFile = c[5].str();
                                        c[6].getAsInteger(10, f.fixOffset);
                                }
                        } else if (c[0] == "S" && c.size() == 4) {
                                fields[c[1].str()].stores.insert(
                                        {c[2].str(), c[3].str()});
                        }
                }
        }

        if (ec) {
                llvm::errs() << "region-tidy: cannot read " << dir << ": "
                             << ec.message() << "\n";
                return 1;
        }

        auto quoted = [](std::string s) {
                for (size_t at = s.find('\''); at != std::string::npos;
                     at = s.find('\'', at + 2)) {
                        s.insert(at, "'");
                }

                return "'" + s + "'";
        };
        std::string yaml;

        for (const auto &[where, f] : fields) {
                std::set<std::string> kinds;

                for (const auto &store : f.stores) {
                        kinds.insert(store.first);
                }

                Verdict v = verdictOf(kinds, f.record, f.name, f.handle, inMark,
                                      hostMark, unmarkedIsOwner);

                if (v.kind == Verdict::Nothing) {
                        continue;
                }

                llvm::outs() << where << ": warning: " << v.message
                             << " [regions]\n";

                if (v.kind == Verdict::Disagree) {
                        for (const auto &store : f.stores) {
                                llvm::outs() << store.second << ": note: "
                                             << described(store.first)
                                             << " here\n";
                        }
                }

                if (v.kind == Verdict::Mark && !f.fixFile.empty()) {
                        std::string at = std::to_string(f.fixOffset);

                        yaml += "  - DiagnosticName: regions\n"
                                "    DiagnosticMessage:\n"
                                "      Message: " + quoted(v.message) + "\n"
                                "      FilePath: " + quoted(f.fixFile) + "\n"
                                "      FileOffset: " + at + "\n"
                                "      Replacements:\n"
                                "        - FilePath: " + quoted(f.fixFile) + "\n"
                                "          Offset: " + at + "\n"
                                "          Length: 0\n"
                                "          ReplacementText: " +
                                quoted(" " + v.mark) + "\n"
                                "    Level: Warning\n";
                }
        }

        if (!fixes.empty()) {
                llvm::raw_fd_ostream out(fixes, ec);

                if (ec) {
                        llvm::errs() << "region-tidy: cannot write " << fixes
                                     << ": " << ec.message() << "\n";
                        return 1;
                }

                out << "---\nMainSourceFile: ''\nDiagnostics:"
                    << (yaml.empty() ? " []\n" : "\n" + yaml) << "...\n";
        }

        return 0;
}

} // namespace region_tidy

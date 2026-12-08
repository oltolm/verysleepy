// regions-stale: a pointer read after what it points into may have gone: a
// container's storage it moved from, or arena memory rewound.
//
// Storage is what a marked pointer field points to; it moves where that field
// is assigned, or a struct holding it, or where a call may do so. Arena memory
// is what a push into an arena returns; a RewindFunctions call rewinds it, all
// of it or back to a mark a MarkFunctions call took, and what was taken before
// the mark stays. A pointer kept in a local, or in a pointer field of a local
// struct - a string's characters - goes stale where what it points into moves
// or is rewound, along the function's control flow, a cleanup at scope exit
// too, and reading it then is reported. What each function does is summed up
// for its callers: the storage of what its parameters point to that it may
// move, the arenas it may rewind, and what its result, or what it writes
// through a parameter, may point into; for other files' functions, in the
// GivenDirectory.

#include "StaleCheck.h"
#include "Project.h"

#include "clang/AST/ASTContext.h"
#include "clang/AST/Attr.h"
#include "clang/ASTMatchers/ASTMatchFinder.h"
#include "clang/Analysis/CFG.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/MemoryBuffer.h"
#include "llvm/Support/raw_ostream.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <map>
#include <optional>
#include <set>
#include <vector>

using namespace clang;
using namespace clang::ast_matchers;

namespace region_tidy {

namespace {

/// A place in memory: its key, and how it is shown. `v:<address>` is a local
/// or parameter, `g:name` a global, `@i` what parameter i points to, `*(k)`
/// what the pointer at k points to, `k.f` a field of k.
struct Place {
        std::string key;
        std::string shown;
};

/// What a pointer may point into, by key: a pointer field's storage, or an
/// arena's memory (`arena.base`). As shown; the arena a field's storage is
/// in, as its mark names it; where it may have moved or been rewound since,
/// with the note that says so; and the marks taken on its arena since it was
/// taken, which a rewind to leaves it be.
struct Borrow {
        Borrow() = default;
        Borrow(std::string shown) : shown(std::move(shown)) {}

        std::string shown;
        std::string arena;
        SourceLocation moved;
        std::string note;
        bool rewound = false;
        std::set<std::string> marks;
};

using Borrows = std::map<std::string, Borrow>;

/// A struct value's pointers, by their field's path in it (`.chars`).
using Fields = std::map<std::string, Borrows>;

/// What each slot may point into: a local pointer, or a pointer field of a
/// local struct, by its place's key; and what pointers must point to, by
/// their place's key: a container's arena handle, as its init set it.
struct State : std::map<std::string, Borrows> {
        std::map<std::string, Place> points;
};

/// What a call does, in its parameters' terms (`@i`) or globals': storage it
/// may move (`k.*`: all of k's), arenas it may rewind (`arena|mark`, no mark
/// all of it), what its result or what it writes through a parameter may
/// point into (`path|key|arena`, the path a field's in a struct, or none, and
/// the arena a field's storage is in), what it writes, and what pointers it
/// leaves pointing where (`pointer|place`).
struct Effects {
        std::set<std::string> moves;
        std::set<std::string> rewinds;
        std::set<std::string> returns;
        std::map<unsigned, std::set<std::string>> out;
        std::set<std::string> sets;
        std::set<std::string> aliases;

        bool operator==(const Effects &o) const
        {
                return moves == o.moves && rewinds == o.rewinds &&
                       returns == o.returns && out == o.out && sets == o.sets &&
                       aliases == o.aliases;
        }

        bool operator!=(const Effects &o) const { return !(*this == o); }
};

/// The project's arena calls: `name:arena[:mark]` rewinds the arena its
/// argument at `arena` points to, back to the mark at `mark` or all of it;
/// `name:arena` takes a mark on one.
struct Arenas {
        std::map<std::string, std::pair<unsigned, int>> rewinds;
        std::map<std::string, unsigned> marks;
};

Arenas arenasOf(StringRef rewinds, StringRef marks)
{
        Arenas out;
        SmallVector<StringRef, 8> parts;

        rewinds.split(parts, ';', -1, false);

        for (StringRef one : parts) {
                SmallVector<StringRef, 3> c;
                unsigned arena = 0;
                int mark = -1;

                one.trim().split(c, ':');

                if (c.size() >= 2 && !c[1].getAsInteger(10, arena) &&
                    (c.size() < 3 || !c[2].getAsInteger(10, mark))) {
                        out.rewinds[c[0].str()] = {arena, mark};
                }
        }

        parts.clear();
        marks.split(parts, ';', -1, false);

        for (StringRef one : parts) {
                auto [name, at] = one.trim().split(':');
                unsigned arena = 0;

                if (!at.getAsInteger(10, arena)) {
                        out.marks[name.str()] = arena;
                }
        }

        return out;
}

/// A pointer field whose mark says where it points holds storage.
bool holdsStorage(const FieldDecl *f)
{
        for (const auto *a : f->specific_attrs<AnnotateAttr>()) {
                if (a->getAnnotation().starts_with("region.in.")) {
                        return true;
                }
        }

        return false;
}

/// A struct holding storage, in a field or a struct held by value.
bool holdsStorage(QualType t)
{
        const auto *rt = t.getCanonicalType()->getAs<RecordType>();
        const RecordDecl *r = rt ? rt->getDecl()->getDefinition() : nullptr;

        if (!r) {
                return false;
        }

        for (const FieldDecl *f : r->fields()) {
                if (holdsStorage(f) || holdsStorage(f->getType())) {
                        return true;
                }
        }

        return false;
}

/// The arena a field's storage is in, the field of `base` its mark names:
/// what an arena handle there points to, or an arena held there by value.
std::string arenaOf(const FieldDecl *f, const std::string &base)
{
        for (const auto *a : f->specific_attrs<AnnotateAttr>()) {
                StringRef name = a->getAnnotation();

                if (!name.consume_front("region.in.")) {
                        continue;
                }

                for (const FieldDecl *g : f->getParent()->fields()) {
                        if (g->getName() != name) {
                                continue;
                        }

                        if (g->getType()->isPointerType()) {
                                return "*(" + base + "." + name.str() + ")";
                        }

                        if (g->getType()->isRecordType()) {
                                return base + "." + name.str();
                        }
                }
        }

        return "";
}

/// The paths of a struct's pointer fields, in structs it holds by value too.
void pointerFields(QualType t, const std::string &prefix, std::vector<std::string> &out,
                   int depth = 0)
{
        const auto *rt = t.getCanonicalType()->getAs<RecordType>();
        const RecordDecl *r = rt ? rt->getDecl()->getDefinition() : nullptr;

        if (!r || depth > 3) {
                return;
        }

        for (const FieldDecl *f : r->fields()) {
                std::string path = prefix + "." + f->getNameAsString();

                if (f->getType()->isPointerType()) {
                        out.push_back(path);
                } else {
                        pointerFields(f->getType(), path, out, depth + 1);
                }
        }
}

/// A pointer, or a struct holding one: what a must-point fact can be about.
bool holdsPointer(QualType t)
{
        std::vector<std::string> paths;

        pointerFields(t, "", paths);
        return t->isPointerType() || !paths.empty();
}

/// In the parameters' or globals' terms, not a local's.
bool rooted(const std::string &key)
{
        return key.find("v:") == std::string::npos;
}

/// A local, or a field of one held by value: a slot the state keeps.
bool slotted(const std::string &key)
{
        return StringRef(key).starts_with("v:") && key.find("*(") == std::string::npos;
}

bool under(const std::string &key, const std::string &root)
{
        return key == root || StringRef(key).starts_with(root + ".");
}

std::string hex(const void *p)
{
        char buf[32];

        snprintf(buf, sizeof buf, "%p", p);
        return buf;
}

/// One function followed along its control flow.
class Flow {
      public:
        Flow(clang::tidy::ClangTidyCheck &check, ASTContext &ctx, const FunctionDecl *fn,
             const Arenas &arenas, const std::map<const FunctionDecl *, Effects> &known,
             const std::map<std::string, Effects> &learned, std::set<std::string> &asked,
             std::set<SourceLocation::UIntTy> *reported)
                : check(check), ctx(ctx), fn(fn), arenas(arenas), known(known),
                  learned(learned), asked(asked), reported(reported)
        {
        }

        /// What the function does; reported too, if `reported` is given.
        Effects run()
        {
                CFG::BuildOptions options;

                options.setAllAlwaysAdd();
                options.AddImplicitDtors = true; // cleanup functions

                std::unique_ptr<CFG> cfg =
                        CFG::buildCFG(fn, fn->getBody(), &ctx, options);

                if (!cfg) {
                        return {};
                }

                noteAssigned(fn->getBody());

                std::vector<std::optional<State>> in(cfg->getNumBlockIDs());

                in[cfg->getEntry().getBlockID()] = State{};

                for (bool changed = true; changed;) {
                        changed = false;

                        for (const CFGBlock *block : *cfg) {
                                if (!in[block->getBlockID()]) {
                                        continue;
                                }

                                State s = *in[block->getBlockID()];

                                follow(*block, s);

                                for (const CFGBlock *next : block->succs()) {
                                        if (next && join(in[next->getBlockID()], s)) {
                                                changed = true;
                                        }
                                }
                        }
                }

                // Again, the states settled: what it does, and what is read stale.
                last = true;

                for (const CFGBlock *block : *cfg) {
                        if (in[block->getBlockID()]) {
                                State s = *in[block->getBlockID()];

                                follow(*block, s);
                        }
                }

                if (const std::optional<State> &exit = in[cfg->getExit().getBlockID()]) {
                        for (const auto &[pointer, place] : exit->points) {
                                if (rooted(pointer) && rooted(place.key)) {
                                        effects.aliases.insert(pointer + "|" + place.key);
                                }
                        }
                }

                return effects;
        }

      private:
        clang::tidy::ClangTidyCheck &check;
        ASTContext &ctx;
        const FunctionDecl *fn;
        const Arenas &arenas;
        const std::map<const FunctionDecl *, Effects> &known;
        const std::map<std::string, Effects> &learned;
        std::set<std::string> &asked; // names looked up in `learned`
        std::set<SourceLocation::UIntTy> *reported;
        std::set<const VarDecl *> assigned; // after their initializer
        std::map<std::string, const VarDecl *> vars; // by key
        std::set<const Expr *> compared; // pointer reads only compared or tested
        const State *now = nullptr; // where follow is
        bool last = false;
        Effects effects;

        /// The locals assigned after their initializer, a field of them too,
        /// or whose address is taken; and the reads only compared, which a
        /// stale address may be.
        void noteAssigned(const Stmt *s)
        {
                if (!s) {
                        return;
                }

                if (const auto *bo = dyn_cast<BinaryOperator>(s);
                    bo && (bo->isComparisonOp() || bo->isLogicalOp())) {
                        compared.insert(bo->getLHS()->IgnoreParens());
                        compared.insert(bo->getRHS()->IgnoreParens());
                } else if (const auto *uo = dyn_cast<UnaryOperator>(s);
                           uo && uo->getOpcode() == UO_LNot) {
                        compared.insert(uo->getSubExpr()->IgnoreParens());
                }

                const Expr *target = nullptr;

                if (const auto *bo = dyn_cast<BinaryOperator>(s);
                    bo && bo->isAssignmentOp()) {
                        target = bo->getLHS();
                } else if (const auto *uo = dyn_cast<UnaryOperator>(s);
                           uo && (uo->isIncrementDecrementOp() ||
                                  uo->getOpcode() == UO_AddrOf)) {
                        target = uo->getSubExpr();
                }

                while (target) {
                        target = target->IgnoreParenImpCasts();

                        if (const auto *m = dyn_cast<MemberExpr>(target)) {
                                const Expr *base = m->getBase()->IgnoreParenImpCasts();
                                const auto *addr = dyn_cast<UnaryOperator>(base);

                                if (!m->isArrow()) {
                                        target = base;
                                } else if (addr && addr->getOpcode() == UO_AddrOf) {
                                        target = addr->getSubExpr();
                                } else {
                                        break;
                                }

                                continue;
                        }

                        if (const auto *ref = dyn_cast<DeclRefExpr>(target)) {
                                if (const auto *v = dyn_cast<VarDecl>(ref->getDecl())) {
                                        assigned.insert(v);
                                }
                        }

                        break;
                }

                for (const Stmt *c : s->children()) {
                        noteAssigned(c);
                }
        }

        static bool join(std::optional<State> &into, const State &from)
        {
                if (!into) {
                        into = from;
                        return true;
                }

                bool changed = false;

                // What a pointer must point to on every way here.
                for (auto it = into->points.begin(); it != into->points.end();) {
                        auto there = from.points.find(it->first);

                        if (there == from.points.end() || there->second.key != it->second.key) {
                                it = into->points.erase(it);
                                changed = true;
                        } else {
                                ++it;
                        }
                }

                for (const auto &[slot, borrows] : from) {
                        Borrows &mine = (*into)[slot];

                        for (const auto &[key, b] : borrows) {
                                auto at = mine.find(key);

                                if (at == mine.end()) {
                                        mine[key] = b;
                                        changed = true;
                                        continue;
                                }

                                Borrow &m = at->second;

                                if (m.moved.isInvalid() && b.moved.isValid()) {
                                        m.moved = b.moved;
                                        m.note = b.note;
                                        m.rewound = b.rewound;
                                        changed = true;
                                }

                                // Taken before a mark on every way here, or not.
                                std::set<std::string> both;

                                for (const std::string &mark : m.marks) {
                                        if (b.marks.count(mark)) {
                                                both.insert(mark);
                                        }
                                }

                                if (both != m.marks) {
                                        m.marks = std::move(both);
                                        changed = true;
                                }
                        }
                }

                return changed;
        }

        /// The place an lvalue is.
        Place objectPlace(const Expr *e)
        {
                e = e->IgnoreParens();

                if (const auto *ref = dyn_cast<DeclRefExpr>(e)) {
                        const auto *v = dyn_cast<VarDecl>(ref->getDecl());

                        if (!v) {
                                return {};
                        }

                        return placeOf(v);
                }

                if (const auto *m = dyn_cast<MemberExpr>(e)) {
                        Place base = m->isArrow() ? pointeePlace(m->getBase())
                                                  : objectPlace(m->getBase());

                        if (base.key.empty()) {
                                return {};
                        }

                        std::string name = m->getMemberDecl()->getNameAsString();

                        return {base.key + "." + name, shownField(base.shown, name)};
                }

                if (const auto *uo = dyn_cast<UnaryOperator>(e);
                    uo && uo->getOpcode() == UO_Deref) {
                        return pointeePlace(uo->getSubExpr());
                }

                if (const auto *sub = dyn_cast<ArraySubscriptExpr>(e)) {
                        Place p = pointeePlace(sub->getBase());

                        if (!p.key.empty() && StringRef(p.shown).starts_with("*")) {
                                p.shown = p.shown.substr(1) + "[]";
                        }

                        return p;
                }

                return {};
        }

        Place placeOf(const VarDecl *v)
        {
                std::string name = v->getNameAsString();

                if (v->hasGlobalStorage()) {
                        return {"g:" + name, name};
                }

                std::string key = "v:" + hex(v);

                vars[key] = v;
                return {key, name};
        }

        static std::string shownField(const std::string &base, const std::string &name)
        {
                return StringRef(base).starts_with("*") ? base.substr(1) + "->" + name
                                                       : base + "." + name;
        }

        /// What a local, or a field of one, holds as it was initialized, if
        /// it is never assigned after: an initializer list's element.
        const Expr *initOf(const std::string &key)
        {
                size_t dot = key.find('.');
                auto it = vars.find(key.substr(0, dot));

                if (it == vars.end()) {
                        return nullptr;
                }

                const VarDecl *v = it->second;

                if (isa<ParmVarDecl>(v) || assigned.count(v) || !v->getInit()) {
                        return nullptr;
                }

                const Expr *e = v->getInit();
                StringRef rest = dot == std::string::npos ? "" : StringRef(key).substr(dot + 1);

                while (!rest.empty()) {
                        auto [name, more] = rest.split('.');
                        const auto *list = dyn_cast<InitListExpr>(e->IgnoreParenImpCasts());
                        const RecordDecl *r =
                                list ? list->getType().getCanonicalType()->getAsRecordDecl()
                                     : nullptr;
                        const FieldDecl *field = nullptr;

                        if (!r) {
                                return nullptr;
                        }

                        for (const FieldDecl *f : r->fields()) {
                                if (f->getName() == name) {
                                        field = f;
                                }
                        }

                        if (!field || field->getFieldIndex() >= list->getNumInits()) {
                                return nullptr;
                        }

                        e = list->getInit(field->getFieldIndex());
                        rest = more;
                }

                return e;
        }

        /// The place a pointer points to.
        Place pointeePlace(const Expr *e)
        {
                e = e->IgnoreParenCasts();

                if (const auto *uo = dyn_cast<UnaryOperator>(e);
                    uo && uo->getOpcode() == UO_AddrOf) {
                        return objectPlace(uo->getSubExpr());
                }

                if (e->getType()->isArrayType()) {
                        return objectPlace(e);
                }

                if (const auto *ref = dyn_cast<DeclRefExpr>(e)) {
                        const auto *p = dyn_cast<ParmVarDecl>(ref->getDecl());

                        if (p && !assigned.count(p) && p->getDeclContext() == fn) {
                                return {"@" + std::to_string(p->getFunctionScopeIndex()),
                                        "*" + p->getNameAsString()};
                        }
                }

                Place o = objectPlace(e);

                return o.key.empty() ? Place{} : pointeeOf(o);
        }

        /// What the pointer at a place points to: what it must, here, or
        /// what it was initialized with points to, if it is never assigned.
        Place pointeeOf(const Place &o)
        {
                if (now) {
                        auto at = now->points.find(o.key);

                        if (at != now->points.end()) {
                                return at->second;
                        }
                }

                if (const Expr *init = initOf(o.key)) {
                        Place alias = pointeePlace(init);

                        if (!alias.key.empty()) {
                                return alias;
                        }
                }

                return {"*(" + o.key + ")", "*" + o.shown};
        }

        /// A place with what pointers it can say point to said so, innermost
        /// first: `*(v:s.a)` what `s.a` was initialized to point to.
        Place normalized(Place p)
        {
                std::string &key = p.key;
                size_t at = key.rfind("*(");

                while (at != std::string::npos) {
                        size_t close = key.find(')', at);

                        if (close == std::string::npos) {
                                break;
                        }

                        std::string inner = key.substr(at + 2, close - at - 2);
                        Place alias;

                        if (now && now->points.count(inner)) {
                                alias = now->points.at(inner);
                        } else if (const Expr *init = initOf(inner)) {
                                alias = pointeePlace(init);
                        }

                        if (!alias.key.empty()) {
                                if (at == 0 && close == key.size() - 1) {
                                        p.shown = alias.shown;
                                }

                                key.replace(at, close - at + 1, alias.key);
                        }

                        if (at == 0) {
                                break;
                        }

                        at = key.rfind("*(", at - 1);
                }

                return p;
        }

        /// What holds an lvalue: the storage, or arena memory.
        Borrows storageOf(const Expr *e, const State &s)
        {
                e = e->IgnoreParens();

                if (const auto *sub = dyn_cast<ArraySubscriptExpr>(e)) {
                        return borrows(sub->getBase(), s);
                }

                if (const auto *uo = dyn_cast<UnaryOperator>(e);
                    uo && uo->getOpcode() == UO_Deref) {
                        return borrows(uo->getSubExpr(), s);
                }

                if (const auto *m = dyn_cast<MemberExpr>(e)) {
                        return m->isArrow() ? borrows(m->getBase(), s)
                                            : storageOf(m->getBase(), s);
                }

                return {};
        }

        /// What a pointer read from an lvalue may point into: what its slot
        /// holds, and a field's own storage.
        Borrows valueOf(const Expr *e, const State &s)
        {
                Place p = objectPlace(e);

                if (p.key.empty()) {
                        return {};
                }

                Borrows out;

                if (!slotted(p.key) || p.key.find('.') != std::string::npos) {
                        const auto *m = dyn_cast<MemberExpr>(e->IgnoreParens());
                        const auto *f = m ? dyn_cast<FieldDecl>(m->getMemberDecl()) : nullptr;
                        Borrow own(p.shown);

                        if (f) {
                                own.arena = arenaOf(f, p.key.substr(0, p.key.size() -
                                                                           f->getName().size() - 1));
                        }

                        out[p.key] = own;
                }

                if (auto at = s.find(p.key); at != s.end()) {
                        out.insert(at->second.begin(), at->second.end());
                }

                return out;
        }

        /// What a pointer value may point into.
        Borrows borrows(const Expr *e, const State &s)
        {
                if (!e || !e->getType()->isPointerType()) {
                        return {};
                }

                e = e->IgnoreParens();

                if (const auto *cast = dyn_cast<ImplicitCastExpr>(e)) {
                        switch (cast->getCastKind()) {
                        case CK_ArrayToPointerDecay:
                                return storageOf(cast->getSubExpr(), s);
                        case CK_LValueToRValue:
                                return valueOf(cast->getSubExpr(), s);
                        default:
                                return borrows(cast->getSubExpr(), s);
                        }
                }

                if (const auto *cast = dyn_cast<CStyleCastExpr>(e)) {
                        return borrows(cast->getSubExpr(), s);
                }

                if (const auto *uo = dyn_cast<UnaryOperator>(e)) {
                        if (uo->getOpcode() == UO_AddrOf) {
                                return storageOf(uo->getSubExpr(), s);
                        }

                        if (uo->isIncrementDecrementOp()) {
                                return valueOf(uo->getSubExpr(), s);
                        }

                        return {};
                }

                if (const auto *bo = dyn_cast<BinaryOperator>(e)) {
                        switch (bo->getOpcode()) {
                        case BO_Add:
                        case BO_Sub:
                                return bo->getLHS()->getType()->isPointerType()
                                               ? borrows(bo->getLHS(), s)
                                               : borrows(bo->getRHS(), s);
                        case BO_Comma:
                        case BO_Assign:
                                return borrows(bo->getRHS(), s);
                        default:
                                return {};
                        }
                }

                if (const auto *c = dyn_cast<AbstractConditionalOperator>(e)) {
                        Borrows out = borrows(c->getTrueExpr(), s);
                        Borrows other = borrows(c->getFalseExpr(), s);

                        out.insert(other.begin(), other.end());
                        return out;
                }

                if (const auto *call = dyn_cast<CallExpr>(e)) {
                        return returned(call)[""];
                }

                if (const auto *se = dyn_cast<StmtExpr>(e)) {
                        const CompoundStmt *body = se->getSubStmt();

                        if (!body->body_empty()) {
                                if (const auto *last = dyn_cast<Expr>(body->body_back())) {
                                        return borrows(last, s);
                                }
                        }
                }

                return {};
        }

        /// What a struct value's pointers may point into, by field path.
        Fields fieldsOf(const Expr *e, const State &s)
        {
                if (!e) {
                        return {};
                }

                e = e->IgnoreParens();

                if (const auto *cast = dyn_cast<ImplicitCastExpr>(e)) {
                        const Expr *sub = cast->getSubExpr();

                        return cast->getCastKind() == CK_LValueToRValue &&
                                               !isa<CompoundLiteralExpr>(sub->IgnoreParens())
                                       ? fieldsHeld(sub, s)
                                       : fieldsOf(sub, s);
                }

                if (const auto *cast = dyn_cast<CStyleCastExpr>(e)) {
                        return fieldsOf(cast->getSubExpr(), s);
                }

                if (const auto *lit = dyn_cast<CompoundLiteralExpr>(e)) {
                        return fieldsOf(lit->getInitializer(), s);
                }

                if (const auto *list = dyn_cast<InitListExpr>(e)) {
                        const RecordDecl *r = list->getType().getCanonicalType()->getAsRecordDecl();
                        Fields out;

                        if (!r) {
                                return {};
                        }

                        for (const FieldDecl *f : r->fields()) {
                                if (f->getFieldIndex() >= list->getNumInits()) {
                                        break;
                                }

                                const Expr *init = list->getInit(f->getFieldIndex());
                                std::string path = "." + f->getNameAsString();

                                if (f->getType()->isPointerType()) {
                                        out[path] = borrows(init, s);
                                } else {
                                        for (auto &[rel, b] : fieldsOf(init, s)) {
                                                out[path + rel] = std::move(b);
                                        }
                                }
                        }

                        return out;
                }

                if (const auto *call = dyn_cast<CallExpr>(e)) {
                        Fields out = returned(call);

                        out.erase("");
                        return out;
                }

                if (const auto *se = dyn_cast<StmtExpr>(e)) {
                        const CompoundStmt *body = se->getSubStmt();

                        if (!body->body_empty()) {
                                if (const auto *last = dyn_cast<Expr>(body->body_back())) {
                                        return fieldsOf(last, s);
                                }
                        }
                }

                if (const auto *c = dyn_cast<AbstractConditionalOperator>(e)) {
                        Fields out = fieldsOf(c->getTrueExpr(), s);

                        for (auto &[rel, b] : fieldsOf(c->getFalseExpr(), s)) {
                                out[rel].insert(b.begin(), b.end());
                        }

                        return out;
                }

                if (const auto *bo = dyn_cast<BinaryOperator>(e);
                    bo && (bo->getOpcode() == BO_Comma || bo->getOpcode() == BO_Assign)) {
                        return fieldsOf(bo->getRHS(), s);
                }

                return {};
        }

        /// A struct lvalue's pointers: what the slots of a local's hold. A
        /// copy of a container owns its storage as the original does.
        Fields fieldsHeld(const Expr *e, const State &s)
        {
                Place p = objectPlace(e);
                std::vector<std::string> paths;
                Fields out;

                if (p.key.empty()) {
                        return {};
                }

                pointerFields(e->getType(), "", paths);

                for (const std::string &path : paths) {
                        Borrows &b = out[path];

                        if (auto at = s.find(p.key + path); at != s.end()) {
                                b.insert(at->second.begin(), at->second.end());
                        }
                }

                return out;
        }

        /// What a call's result may point into, by field path; "" a pointer.
        Fields returned(const CallExpr *call)
        {
                Fields out;
                const Effects *fx = effectsOf(call->getDirectCallee());

                if (!fx) {
                        return out;
                }

                std::vector<Place> args = argumentsOf(call);

                for (const std::string &entry : fx->returns) {
                        auto [path, rest] = StringRef(entry).split('|');
                        auto [key, arena] = rest.split('|');
                        Place p = substituted(key.str(), args);
                        Borrow b(p.shown);

                        if (!arena.empty()) {
                                b.arena = substituted(arena.str(), args).key;
                        }

                        if (!p.key.empty()) {
                                out[path.str()][p.key] = b;
                        }
                }

                return out;
        }

        std::vector<Place> argumentsOf(const CallExpr *call)
        {
                std::vector<Place> args;

                for (const Expr *arg : call->arguments()) {
                        args.push_back(pointeePlace(arg));
                }

                return args;
        }

        const Effects *effectsOf(const FunctionDecl *callee)
        {
                if (!callee) {
                        return nullptr;
                }

                auto at = known.find(callee->getCanonicalDecl());

                if (at != known.end()) {
                        return &at->second;
                }

                asked.insert(callee->getNameAsString());

                auto there = learned.find(callee->getNameAsString());

                return there == learned.end() ? nullptr : &there->second;
        }

        /// An effect's place in the caller's terms: `@i` what argument i
        /// points to.
        Place substituted(const std::string &key, const std::vector<Place> &args)
        {
                size_t at = key.find('@');

                if (at == std::string::npos) {
                        return {key, StringRef(key).starts_with("g:") ? key.substr(2) : key};
                }

                size_t end = at + 1;

                while (end < key.size() && isdigit((unsigned char)key[end])) {
                        end++;
                }

                unsigned index = 0;

                if (StringRef(key).slice(at + 1, end).getAsInteger(10, index) ||
                    index >= args.size() || args[index].key.empty()) {
                        return {};
                }

                const Place &base = args[index];
                std::string rest = key.substr(end);
                std::string shown = key.substr(0, at) + base.shown + rest;

                // `@i.f`, the common case, shown as the caller spells it.
                if (at == 0 && rest.find_first_of("*()") == std::string::npos) {
                        shown = base.shown;

                        for (StringRef r = StringRef(rest).drop_front(rest.empty() ? 0 : 1);
                             !r.empty();) {
                                auto [name, more] = r.split('.');

                                shown = shownField(shown, name.str());
                                r = more;
                        }
                }

                return normalized({key.substr(0, at) + base.key + rest, shown});
        }

        void move(const std::string &key, bool whole, SourceLocation at, State &s,
                  const std::string &shown)
        {
                for (auto &[slot, borrows] : s) {
                        for (auto &[k, b] : borrows) {
                                if ((k == key || (whole && StringRef(k).starts_with(key + "."))) &&
                                    b.moved.isInvalid()) {
                                        b.moved = at;
                                        b.rewound = false;
                                        b.note = "'" + (whole ? shown : b.shown) +
                                                 "' may move here";
                                }
                        }
                }

                if (last && rooted(key)) {
                        effects.moves.insert(whole ? key + ".*" : key);
                }
        }

        /// The arena at `arena` rewound to `mark`: "" all of it, "?" to a
        /// mark not known.
        void rewind(const Place &arena, const std::string &mark, SourceLocation at,
                    const std::string &where, State &s)
        {
                for (auto &[slot, borrows] : s) {
                        for (auto &[k, b] : borrows) {
                                bool in = StringRef(normalized({k, ""}).key)
                                                  .starts_with(arena.key + ".") ||
                                          (!b.arena.empty() &&
                                           normalized({b.arena, ""}).key == arena.key);

                                if (in && b.moved.isInvalid() &&
                                    (mark.empty() || !b.marks.count(mark))) {
                                        b.moved = at;
                                        b.rewound = true;
                                        b.shown = arena.shown;
                                        b.note = "'" + arena.shown + "' may be rewound " + where;
                                }
                        }
                }

                if (last && rooted(arena.key)) {
                        if (mark.empty() || mark == "?") {
                                effects.rewinds.insert(arena.key + "|");
                        } else if (rooted(mark)) {
                                effects.rewinds.insert(arena.key + "|" + mark);
                        }
                }
        }

        void markTaken(const Place &arena, const std::string &mark, State &s)
        {
                for (auto &[slot, borrows] : s) {
                        for (auto &[k, b] : borrows) {
                                if (StringRef(normalized({k, ""}).key)
                                            .starts_with(arena.key + ".") ||
                                    (!b.arena.empty() &&
                                     normalized({b.arena, ""}).key == arena.key)) {
                                        b.marks.insert(mark);
                                }
                        }
                }
        }

        /// A mark taken where `e`, a MarkFunctions call, is kept at `mark`.
        void markedBy(const Expr *e, const std::string &mark, State &s)
        {
                const auto *call = e ? dyn_cast<CallExpr>(e->IgnoreParenImpCasts()) : nullptr;
                const FunctionDecl *callee = call ? call->getDirectCallee() : nullptr;

                if (!callee) {
                        return;
                }

                auto at = arenas.marks.find(callee->getNameAsString());

                if (at != arenas.marks.end() && at->second < call->getNumArgs()) {
                        Place arena = pointeePlace(call->getArg(at->second));

                        if (!arena.key.empty()) {
                                markTaken(arena, mark, s);
                        }
                }
        }

        /// The marks an initializer list takes, by its fields' places.
        void markedIn(const Expr *e, const std::string &key, State &s)
        {
                const auto *list = e ? dyn_cast<InitListExpr>(e->IgnoreParenImpCasts()) : nullptr;
                const RecordDecl *r =
                        list ? list->getType().getCanonicalType()->getAsRecordDecl() : nullptr;

                if (!r) {
                        markedBy(e, key, s);
                        return;
                }

                for (const FieldDecl *f : r->fields()) {
                        if (f->getFieldIndex() < list->getNumInits()) {
                                markedIn(list->getInit(f->getFieldIndex()),
                                         key + "." + f->getNameAsString(), s);
                        }
                }
        }

        void apply(const Effects &fx, const std::vector<Place> &args, SourceLocation at,
                   const std::string &where, State &s)
        {
                for (const std::string &m : fx.moves) {
                        bool whole = StringRef(m).ends_with(".*");
                        Place p = substituted(whole ? m.substr(0, m.size() - 2) : m, args);

                        if (!p.key.empty()) {
                                move(p.key, whole, at, s, p.shown);
                        }
                }

                for (const std::string &r : fx.rewinds) {
                        auto [arenaKey, markKey] = StringRef(r).split('|');
                        Place arena = substituted(arenaKey.str(), args);
                        std::string mark;

                        if (arena.key.empty()) {
                                continue;
                        }

                        if (!markKey.empty()) {
                                mark = substituted(markKey.str(), args).key;
                                mark = mark.empty() ? "?" : mark;
                        }

                        rewind(arena, mark, at, where, s);
                }
        }

        void read(const Expr *e, SourceLocation at, const State &s)
        {
                Place p = objectPlace(e);

                if (!last || !reported || !slotted(p.key)) {
                        return;
                }

                for (const auto &[slot, borrows] : s) {
                        if (!under(slot, p.key)) {
                                continue;
                        }

                        for (const auto &[key, b] : borrows) {
                                if (b.moved.isInvalid()) {
                                        continue;
                                }

                                if (reported->insert(at.getRawEncoding()).second) {
                                        std::string name = p.shown + slot.substr(p.key.size());
                                        const SourceManager &sm = ctx.getSourceManager();

                                        if (b.rewound) {
                                                check.diag(at, "'%0' may point into '%1', "
                                                               "rewound since")
                                                        << name << b.shown;
                                        } else {
                                                check.diag(at, "'%0' may point into the "
                                                               "storage '%1' had before it "
                                                               "moved")
                                                        << name << b.shown;
                                        }

                                        check.diag(sm.getExpansionLoc(b.moved), "%0",
                                                   DiagnosticIDs::Note)
                                                << b.note;
                                }

                                return;
                        }
                }
        }

        void follow(const CFGBlock &block, State &s)
        {
                now = &s;

                for (const CFGElement &element : block) {
                        if (auto stmt = element.getAs<CFGStmt>()) {
                                step(stmt->getStmt(), s);
                        } else if (auto cleanup = element.getAs<CFGCleanupFunction>()) {
                                cleanUp(cleanup->getVarDecl(), cleanup->getFunctionDecl(), s);
                        }
                }
        }

        /// `T v __attribute__((cleanup(f)))` going out of scope: f(&v).
        void cleanUp(const VarDecl *v, const FunctionDecl *f, State &s)
        {
                if (!f) {
                        return;
                }

                std::vector<Place> args{placeOf(v)};
                std::string where = "where '" + v->getNameAsString() + "' goes out of scope";

                if (const Effects *fx = effectsOf(f)) {
                        apply(*fx, args, v->getLocation(), where, s);
                }

                auto at = arenas.rewinds.find(f->getNameAsString());

                if (at != arenas.rewinds.end() && at->second.first == 0) {
                        rewind(args[0], at->second.second < 0 ? "" : "?", v->getLocation(),
                               where, s);
                }
        }

        void step(const Stmt *st, State &s)
        {
                if (const auto *ds = dyn_cast<DeclStmt>(st)) {
                        for (const Decl *d : ds->decls()) {
                                const auto *v = dyn_cast<VarDecl>(d);

                                if (!v || v->hasGlobalStorage()) {
                                        continue;
                                }

                                Place p = placeOf(v);

                                assignTo(p, v->getType(), v->getInit(), s);
                                markedIn(v->getInit(), p.key, s);
                        }

                        return;
                }

                if (const auto *cast = dyn_cast<ImplicitCastExpr>(st)) {
                        if (cast->getCastKind() == CK_LValueToRValue &&
                            !compared.count(cast)) {
                                read(cast->getSubExpr(), cast->getExprLoc(), s);
                        }

                        return;
                }

                if (const auto *rs = dyn_cast<ReturnStmt>(st)) {
                        if (!last || !rs->getRetValue()) {
                                return;
                        }

                        const Expr *value = rs->getRetValue();
                        Fields given;

                        if (value->getType()->isPointerType()) {
                                given[""] = borrows(value, s);
                        } else {
                                given = fieldsOf(value, s);
                        }

                        for (const auto &[path, b] : given) {
                                for (const auto &[key, one] : b) {
                                        std::string arena = normalized({one.arena, ""}).key;

                                        if (rooted(key)) {
                                                effects.returns.insert(
                                                        path + "|" + key + "|" +
                                                        (rooted(arena) ? arena : ""));
                                        }
                                }
                        }

                        return;
                }

                if (const auto *bo = dyn_cast<BinaryOperator>(st)) {
                        if (bo->getOpcode() == BO_Assign) {
                                assign(bo, s);
                        }

                        return;
                }

                if (const auto *call = dyn_cast<CallExpr>(st)) {
                        called(call, s);
                }
        }

        void called(const CallExpr *call, State &s)
        {
                const FunctionDecl *callee = call->getDirectCallee();
                const Effects *fx = effectsOf(callee);
                std::vector<Place> args = argumentsOf(call);

                if (fx) {
                        apply(*fx, args, call->getExprLoc(), "here", s);
                }

                auto rw = callee ? arenas.rewinds.find(callee->getNameAsString())
                                 : arenas.rewinds.end();

                if (rw != arenas.rewinds.end() && rw->second.first < args.size() &&
                    !args[rw->second.first].key.empty()) {
                        std::string mark;
                        int at = rw->second.second;

                        if (at >= 0 && (unsigned)at < call->getNumArgs()) {
                                const Expr *m = call->getArg(at)->IgnoreParenImpCasts();
                                const auto *zero = dyn_cast<IntegerLiteral>(m);

                                if (!zero || zero->getValue() != 0) {
                                        mark = objectPlace(m).key;
                                        mark = mark.empty() ? "?" : mark;
                                }
                        }

                        rewind(args[rw->second.first], mark, call->getExprLoc(), "here", s);
                }

                // What it writes, and what it leaves pointers pointing to; a
                // call not known may write what any argument points to, and
                // any call a global.
                std::vector<std::string> written;

                if (fx) {
                        for (const std::string &key : fx->sets) {
                                written.push_back(substituted(key, args).key);
                        }
                } else {
                        for (unsigned i = 0; i < args.size(); i++) {
                                QualType t = call->getArg(i)->IgnoreParenImpCasts()->getType();

                                if (t->isPointerType() && holdsPointer(t->getPointeeType())) {
                                        written.push_back(args[i].key);
                                }
                        }
                }

                for (const std::string &key : written) {
                        if (!key.empty()) {
                                forget(key, s);

                                if (last && key.find('@') != std::string::npos && rooted(key)) {
                                        effects.sets.insert(key);
                                }
                        }
                }

                for (auto it = s.points.begin(); it != s.points.end();) {
                        bool global = it->first.find("g:") != std::string::npos ||
                                      it->second.key.find("*(g:") != std::string::npos;

                        it = global ? s.points.erase(it) : std::next(it);
                }

                for (const std::string &entry : fx ? fx->aliases : std::set<std::string>()) {
                        auto [pointer, place] = StringRef(entry).split('|');
                        Place from = substituted(pointer.str(), args);
                        Place to = substituted(place.str(), args);

                        if (!from.key.empty() && !to.key.empty()) {
                                s.points[from.key] = to;
                        }
                }

                // f(&v): v is what f writes there, if it is known.
                for (unsigned j = 0; j < call->getNumArgs(); j++) {
                        const auto *uo =
                                dyn_cast<UnaryOperator>(call->getArg(j)->IgnoreParenCasts());

                        if (!uo || uo->getOpcode() != UO_AddrOf) {
                                continue;
                        }

                        Place p = objectPlace(uo->getSubExpr());
                        QualType t = uo->getSubExpr()->getType();

                        if (!slotted(p.key) ||
                            !(t->isPointerType() || t->isRecordType())) {
                                continue;
                        }

                        Fields given;

                        if (fx) {
                                if (auto at = fx->out.find(j); at != fx->out.end()) {
                                        for (const std::string &entry : at->second) {
                                                auto [path, rest] = StringRef(entry).split('|');
                                                auto [key, arena] = rest.split('|');
                                                Place q = substituted(key.str(), args);
                                                Borrow b(q.shown);

                                                if (!arena.empty()) {
                                                        b.arena = substituted(arena.str(), args)
                                                                          .key;
                                                }

                                                if (!q.key.empty()) {
                                                        given[path.str()][q.key] = b;
                                                }
                                        }
                                }
                        }

                        clear(p.key, s);

                        for (auto &[path, b] : given) {
                                s[p.key + path] = std::move(b);
                        }
                }
        }

        static void clear(const std::string &key, State &s)
        {
                for (auto it = s.begin(); it != s.end();) {
                        it = under(it->first, key) ? s.erase(it) : std::next(it);
                }
        }

        /// What pointers must point to, no more where `key` is written: at
        /// it or in it, or through a pointer there.
        static void forget(const std::string &key, State &s)
        {
                auto through = [&](const std::string &k) {
                        return k.find("*(" + key + ")") != std::string::npos ||
                               k.find("*(" + key + ".") != std::string::npos;
                };

                for (auto it = s.points.begin(); it != s.points.end();) {
                        bool gone = under(it->first, key) || through(it->first) ||
                                    through(it->second.key);

                        it = gone ? s.points.erase(it) : std::next(it);
                }
        }

        /// What the pointers in a struct value must point to, by field path.
        void pointsIn(const Expr *e, const std::string &path,
                      std::map<std::string, Place> &out)
        {
                e = e ? e->IgnoreParens() : nullptr;

                if (const auto *cast = e ? dyn_cast<ImplicitCastExpr>(e) : nullptr;
                    cast && isa<CompoundLiteralExpr>(cast->getSubExpr()->IgnoreParens())) {
                        e = cast->getSubExpr()->IgnoreParens();
                }

                if (const auto *lit = e ? dyn_cast<CompoundLiteralExpr>(e) : nullptr) {
                        e = lit->getInitializer();
                }

                if (const auto *cast = e ? dyn_cast<ImplicitCastExpr>(e) : nullptr;
                    cast && cast->getCastKind() == CK_LValueToRValue) {
                        Place from = objectPlace(cast->getSubExpr());

                        for (const auto &[k, place] : now->points) {
                                if (!from.key.empty() && under(k, from.key) && k != from.key) {
                                        out[path + k.substr(from.key.size())] = place;
                                }
                        }

                        return;
                }

                const auto *list = e ? dyn_cast<InitListExpr>(e) : nullptr;
                const RecordDecl *r =
                        list ? list->getType().getCanonicalType()->getAsRecordDecl() : nullptr;

                if (!r) {
                        return;
                }

                for (const FieldDecl *f : r->fields()) {
                        if (f->getFieldIndex() >= list->getNumInits()) {
                                break;
                        }

                        const Expr *init = list->getInit(f->getFieldIndex());
                        std::string at = path + "." + f->getNameAsString();

                        if (f->getType()->isPointerType()) {
                                if (Place to = pointeePlace(init); !to.key.empty()) {
                                        out[at] = to;
                                }
                        } else {
                                pointsIn(init, at, out);
                        }
                }
        }

        /// A place given a value: what pointers there must point to, and a
        /// slot's, or a local struct's, what they may point into.
        void assignTo(const Place &p, QualType t, const Expr *value, State &s)
        {
                if (p.key.empty()) {
                        return;
                }

                std::map<std::string, Place> points;

                if (t->isPointerType()) {
                        if (Place to = value ? pointeePlace(value) : Place{}; !to.key.empty()) {
                                points[""] = to;
                        }
                } else if (t->isRecordType()) {
                        pointsIn(value, "", points);
                }

                forget(p.key, s);

                for (auto &[path, to] : points) {
                        s.points[p.key + path] = std::move(to);
                }

                if (last && p.key.find('@') != std::string::npos && rooted(p.key) &&
                    holdsPointer(t)) {
                        effects.sets.insert(p.key);
                }

                if (!slotted(p.key)) {
                        return;
                }

                if (t->isPointerType()) {
                        s[p.key] = borrows(value, s);
                } else if (t->isRecordType()) {
                        Fields given = fieldsOf(value, s);

                        clear(p.key, s);

                        for (auto &[path, b] : given) {
                                s[p.key + path] = std::move(b);
                        }
                }
        }

        void assign(const BinaryOperator *bo, State &s)
        {
                const Expr *lhs = bo->getLHS()->IgnoreParens();
                QualType t = lhs->getType();
                Place p = objectPlace(lhs);
                const auto *m = dyn_cast<MemberExpr>(lhs);
                const auto *f = m ? dyn_cast<FieldDecl>(m->getMemberDecl()) : nullptr;
                bool whole = holdsStorage(t);

                if (!p.key.empty() && (whole || (f && holdsStorage(f)))) {
                        move(p.key, whole, bo->getExprLoc(), s, p.shown);
                }

                // *out = v, out->f = v: what a parameter points to is given v.
                if (last && StringRef(p.key).starts_with("@") &&
                    p.key.find("*(") == std::string::npos) {
                        size_t end = 1;

                        while (end < p.key.size() && isdigit((unsigned char)p.key[end])) {
                                end++;
                        }

                        unsigned index = 0;
                        std::string path = p.key.substr(end);
                        Fields given;

                        if (!StringRef(p.key).slice(1, end).getAsInteger(10, index)) {
                                if (t->isPointerType()) {
                                        given[""] = borrows(bo->getRHS(), s);
                                } else {
                                        given = fieldsOf(bo->getRHS(), s);
                                }
                        }

                        for (const auto &[rel, b] : given) {
                                for (const auto &[key, one] : b) {
                                        std::string arena = normalized({one.arena, ""}).key;

                                        if (rooted(key)) {
                                                effects.out[index].insert(
                                                        path + rel + "|" + key + "|" +
                                                        (rooted(arena) ? arena : ""));
                                        }
                                }
                        }
                }

                assignTo(p, t, bo->getRHS(), s);
                markedBy(bo->getRHS(), p.key, s);
        }
};

} // namespace

StaleCheck::StaleCheck(StringRef name, clang::tidy::ClangTidyContext *context)
        : ClangTidyCheck(name, context),
          projectRoot(normalizedPath(Options.get("ProjectRoot", ""))),
          vendor(Options.getLocalOrGlobal("VendorDirectory", "third_party").str()),
          rewindFunctions(Options.getLocalOrGlobal("RewindFunctions",
                                                   "arena_clear:0;arena_release:0")
                                  .str()),
          markFunctions(Options.getLocalOrGlobal("MarkFunctions", "").str()),
          givenDirectory(Options.get("GivenDirectory", "").str()),
          learnedDirectory(Options.get("LearnedDirectory", givenDirectory).str())
{
        if (projectRoot.empty()) {
                configurationDiag("ProjectRoot must name the checkout to check");
        }
}

void StaleCheck::storeOptions(clang::tidy::ClangTidyOptions::OptionMap &options)
{
        Options.store(options, "ProjectRoot", projectRoot);
        Options.store(options, "VendorDirectory", vendor);
        Options.store(options, "RewindFunctions", rewindFunctions);
        Options.store(options, "MarkFunctions", markFunctions);
        Options.store(options, "GivenDirectory", givenDirectory);
        Options.store(options, "LearnedDirectory", learnedDirectory);
}

void StaleCheck::registerMatchers(MatchFinder *finder)
{
        finder->addMatcher(functionDecl(isDefinition()).bind("fn"), this);
}

void StaleCheck::check(const MatchFinder::MatchResult &result)
{
        const auto *fn = result.Nodes.getNodeAs<FunctionDecl>("fn");

        if (!fn || !fn->hasBody() ||
            !inProject(*result.SourceManager, fn->getLocation(), projectRoot, vendor)) {
                return;
        }

        sm = result.SourceManager;
        astContext = result.Context;
        functions.push_back(fn);
}

void StaleCheck::onEndOfTranslationUnit()
{
        if (!astContext) {
                return;
        }

        Arenas arenas = arenasOf(rewindFunctions, markFunctions);

        // Other files' functions, as the last run wrote them: `M name key`
        // storage it may move, `W name arena mark` an arena it may rewind,
        // `R name path|key|arena` what its result may point into, `O name
        // index path|key|arena` what it writes through a parameter may, `S
        // name key` what it writes, `A name pointer place` where it leaves a
        // pointer pointing.
        std::map<std::string, Effects> learned;
        std::error_code ec;

        for (llvm::sys::fs::directory_iterator it(givenDirectory, ec), end;
             !givenDirectory.empty() && it != end && !ec; it.increment(ec)) {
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

                        if (c[0] == "M" && c.size() == 3) {
                                learned[c[1].str()].moves.insert(c[2].str());
                        } else if (c[0] == "W" && c.size() == 4) {
                                learned[c[1].str()].rewinds.insert(c[2].str() + "|" +
                                                                   c[3].str());
                        } else if (c[0] == "S" && c.size() == 3) {
                                learned[c[1].str()].sets.insert(c[2].str());
                        } else if (c[0] == "A" && c.size() == 4) {
                                learned[c[1].str()].aliases.insert(c[2].str() + "|" +
                                                                   c[3].str());
                        } else if (c[0] == "R" && c.size() == 3) {
                                learned[c[1].str()].returns.insert(c[2].str());
                        } else if (c[0] == "O" && c.size() == 4 &&
                                   !c[2].getAsInteger(10, index)) {
                                learned[c[1].str()].out[index].insert(c[3].str());
                        }
                }
        }

        // This file's functions, until what each does holds still.
        std::map<const FunctionDecl *, Effects> known;
        std::set<std::string> asked;

        for (int round = 0; round < 8; round++) {
                bool changed = false;

                for (const FunctionDecl *fn : functions) {
                        Effects e = Flow(*this, *astContext, fn, arenas, known, learned,
                                         asked, nullptr)
                                            .run();
                        Effects &mine = known[fn->getCanonicalDecl()];

                        if (e != mine) {
                                mine = std::move(e);
                                changed = true;
                        }
                }

                if (!changed) {
                        break;
                }
        }

        std::set<SourceLocation::UIntTy> reported;

        for (const FunctionDecl *fn : functions) {
                Flow(*this, *astContext, fn, arenas, known, learned, asked, &reported)
                        .run();
        }

        if (!learnedDirectory.empty() && sm) {
                std::vector<std::string> lines;

                for (const FunctionDecl *fn : functions) {
                        if (!fn->isExternallyVisible()) {
                                continue;
                        }

                        const Effects &e = known[fn->getCanonicalDecl()];
                        std::string name = fn->getNameAsString();

                        for (const std::string &key : e.moves) {
                                lines.push_back("M\t" + name + "\t" + key + "\n");
                        }

                        for (const std::string &r : e.rewinds) {
                                auto [arena, mark] = StringRef(r).split('|');

                                lines.push_back("W\t" + name + "\t" + arena.str() + "\t" +
                                                mark.str() + "\n");
                        }

                        for (const std::string &entry : e.returns) {
                                lines.push_back("R\t" + name + "\t" + entry + "\n");
                        }

                        for (const std::string &key : e.sets) {
                                lines.push_back("S\t" + name + "\t" + key + "\n");
                        }

                        for (const std::string &entry : e.aliases) {
                                auto [pointer, place] = StringRef(entry).split('|');

                                lines.push_back("A\t" + name + "\t" + pointer.str() + "\t" +
                                                place.str() + "\n");
                        }

                        for (const auto &[index, entries] : e.out) {
                                for (const std::string &entry : entries) {
                                        lines.push_back("O\t" + name + "\t" +
                                                        std::to_string(index) + "\t" +
                                                        entry + "\n");
                                }
                        }
                }

                std::sort(lines.begin(), lines.end());

                std::string unit =
                        pathOf(*sm, sm->getLocForStartOfFile(sm->getMainFileID()));
                std::string path = learnedDirectory + "/" +
                                   std::to_string(std::hash<std::string>{}(unit)) +
                                   "-stale.given";
                std::error_code made = llvm::sys::fs::create_directories(learnedDirectory);
                llvm::raw_fd_ostream file(path, made);

                if (made) {
                        llvm::errs() << "region-tidy: cannot write " << path << ": "
                                     << made.message() << "\n";
                } else {
                        for (const std::string &line : lines) {
                                file << line;
                        }
                }

                // The names whose facts it read: it runs again when they change.
                llvm::raw_fd_ostream uses(learnedDirectory + "/" +
                                                  std::to_string(std::hash<std::string>{}(
                                                          unit)) +
                                                  "-stale.uses",
                                          made);

                if (!made) {
                        uses << "F\t" << unit << "\n";

                        for (const std::string &name : asked) {
                                uses << name << "\n";
                        }
                }
        }

        functions.clear();
        astContext = nullptr;
}

} // namespace region_tidy

// regions-stale: a pointer into a container's storage, read after the
// container may have moved it.
//
// A container's storage is what a marked pointer field points to; it moves
// where that field is assigned, or the struct holding it, or where a call may
// do so. A local pointer taken from storage - the field's value, an element's
// address, what a call returns or writes out of it - goes stale where its
// storage moves, along the function's control flow, and reading it then is
// reported. What each function does is summed up for its callers: the storage
// of what its parameters point to that it may move, returns or writes through
// a parameter; for other files' functions, in the GivenDirectory.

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

/// Storage a pointer may point into, by its pointer's place: as shown, and
/// where it may have moved since, if it may have.
struct Borrow {
        std::string shown;
        SourceLocation moved;
};

using Borrows = std::map<std::string, Borrow>;
using State = std::map<const VarDecl *, Borrows>;

/// What a call does, in its parameters' terms (`@i`) or globals': storage it
/// may move (`k.*`: all of k's), its result may point into, and what it may
/// write through a parameter may point into.
struct Effects {
        std::set<std::string> moves;
        std::set<std::string> returns;
        std::map<unsigned, std::set<std::string>> out;

        bool operator==(const Effects &o) const
        {
                return moves == o.moves && returns == o.returns && out == o.out;
        }

        bool operator!=(const Effects &o) const { return !(*this == o); }
};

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

/// In the parameters' or globals' terms, not a local's.
bool rooted(const std::string &key)
{
        return key.find("v:") == std::string::npos;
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
             const std::map<const FunctionDecl *, Effects> &known,
             const std::map<std::string, Effects> &learned,
             std::set<std::string> &asked, std::set<SourceLocation::UIntTy> *reported)
                : check(check), ctx(ctx), fn(fn), known(known), learned(learned),
                  asked(asked), reported(reported)
        {
        }

        /// What the function does; reported too, if `reported` is given.
        Effects run()
        {
                CFG::BuildOptions options;

                options.setAllAlwaysAdd();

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

                return effects;
        }

      private:
        clang::tidy::ClangTidyCheck &check;
        ASTContext &ctx;
        const FunctionDecl *fn;
        const std::map<const FunctionDecl *, Effects> &known;
        const std::map<std::string, Effects> &learned;
        std::set<std::string> &asked; // names looked up in `learned`
        std::set<SourceLocation::UIntTy> *reported;
        std::set<const VarDecl *> assigned; // after their initializer
        bool last = false;
        Effects effects;

        void noteAssigned(const Stmt *s)
        {
                if (!s) {
                        return;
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

                if (target) {
                        if (const auto *ref =
                                    dyn_cast<DeclRefExpr>(target->IgnoreParens())) {
                                if (const auto *v = dyn_cast<VarDecl>(ref->getDecl())) {
                                        assigned.insert(v);
                                }
                        }
                }

                for (const Stmt *c : s->children()) {
                        noteAssigned(c);
                }
        }

        static bool tracked(const VarDecl *v)
        {
                return !v->hasGlobalStorage() && v->getType()->isPointerType();
        }

        static bool join(std::optional<State> &into, const State &from)
        {
                if (!into) {
                        into = from;
                        return true;
                }

                bool changed = false;

                for (const auto &[v, borrows] : from) {
                        Borrows &mine = (*into)[v];

                        for (const auto &[key, b] : borrows) {
                                auto at = mine.find(key);

                                if (at == mine.end()) {
                                        mine[key] = b;
                                        changed = true;
                                } else if (at->second.moved.isInvalid() &&
                                           b.moved.isValid()) {
                                        at->second.moved = b.moved;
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

                        std::string name = v->getNameAsString();

                        return {v->hasGlobalStorage() ? "g:" + name : "v:" + hex(v), name};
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

        static std::string shownField(const std::string &base, const std::string &name)
        {
                return StringRef(base).starts_with("*") ? base.substr(1) + "->" + name
                                                       : base + "." + name;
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
                        const auto *v = dyn_cast<VarDecl>(ref->getDecl());

                        if (v && !assigned.count(v)) {
                                const auto *p = dyn_cast<ParmVarDecl>(v);

                                if (p && p->getDeclContext() == fn) {
                                        return {"@" + std::to_string(
                                                              p->getFunctionScopeIndex()),
                                                "*" + p->getNameAsString()};
                                }

                                // Never assigned: an alias of what it was given.
                                if (!p && !v->hasGlobalStorage() && v->getInit()) {
                                        Place alias = pointeePlace(v->getInit());

                                        if (!alias.key.empty()) {
                                                return alias;
                                        }
                                }
                        }
                }

                Place o = objectPlace(e);

                if (o.key.empty()) {
                        return {};
                }

                return {"*(" + o.key + ")", "*" + o.shown};
        }

        /// The storage holding an lvalue.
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

        /// The storage a pointer read from an lvalue may point into.
        Borrows valueOf(const Expr *e, const State &s)
        {
                e = e->IgnoreParens();

                if (const auto *ref = dyn_cast<DeclRefExpr>(e)) {
                        const auto *v = dyn_cast<VarDecl>(ref->getDecl());

                        if (v && tracked(v)) {
                                auto at = s.find(v);

                                return at == s.end() ? Borrows{} : at->second;
                        }
                }

                Place p = objectPlace(e);

                if (p.key.empty()) {
                        return {};
                }

                return {{p.key, {p.shown, {}}}};
        }

        /// The storage a pointer value may point into.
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

                        for (const auto &one : borrows(c->getFalseExpr(), s)) {
                                out.insert(one);
                        }

                        return out;
                }

                if (const auto *call = dyn_cast<CallExpr>(e)) {
                        Borrows out;

                        if (const Effects *fx = effectsOf(call)) {
                                for (const std::string &key : fx->returns) {
                                        Place p = substituted(key, call);

                                        if (!p.key.empty()) {
                                                out[p.key] = {p.shown, {}};
                                        }
                                }
                        }

                        return out;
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

        const Effects *effectsOf(const CallExpr *call)
        {
                const FunctionDecl *callee = call->getDirectCallee();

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
        Place substituted(const std::string &key, const CallExpr *call)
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
                    index >= call->getNumArgs()) {
                        return {};
                }

                Place base = pointeePlace(call->getArg(index));

                if (base.key.empty()) {
                        return {};
                }

                std::string rest = key.substr(end);
                std::string shown = key.substr(0, at) + base.shown + rest;

                // `@i.f`, the common case, shown as the caller spells it.
                if (at == 0 && StringRef(rest).starts_with(".") &&
                    rest.find_first_of(".*()", 1) == std::string::npos) {
                        shown = shownField(base.shown, rest.substr(1));
                }

                return {key.substr(0, at) + base.key + rest, shown};
        }

        void move(const std::string &key, bool whole, SourceLocation at, State &s)
        {
                for (auto &[v, borrows] : s) {
                        for (auto &[k, b] : borrows) {
                                if ((k == key || (whole && StringRef(k).starts_with(key + "."))) &&
                                    b.moved.isInvalid()) {
                                        b.moved = at;
                                }
                        }
                }

                if (last && rooted(key)) {
                        effects.moves.insert(whole ? key + ".*" : key);
                }
        }

        void read(const VarDecl *v, SourceLocation at, const State &s)
        {
                auto found = s.find(v);

                if (!last || !reported || found == s.end()) {
                        return;
                }

                const SourceManager &sm = ctx.getSourceManager();

                for (const auto &[key, b] : found->second) {
                        if (b.moved.isInvalid()) {
                                continue;
                        }

                        if (reported->insert(at.getRawEncoding()).second) {
                                check.diag(at, "'%0' may point into the storage "
                                               "'%1' had before it moved")
                                        << v->getName() << b.shown;
                                check.diag(sm.getExpansionLoc(b.moved),
                                           "'%0' may move here", DiagnosticIDs::Note)
                                        << b.shown;
                        }

                        return;
                }
        }

        void follow(const CFGBlock &block, State &s)
        {
                for (const CFGElement &element : block) {
                        if (auto stmt = element.getAs<CFGStmt>()) {
                                step(stmt->getStmt(), s);
                        }
                }
        }

        void step(const Stmt *st, State &s)
        {
                if (const auto *ds = dyn_cast<DeclStmt>(st)) {
                        for (const Decl *d : ds->decls()) {
                                if (const auto *v = dyn_cast<VarDecl>(d); v && tracked(v)) {
                                        s[v] = borrows(v->getInit(), s);
                                }
                        }

                        return;
                }

                if (const auto *cast = dyn_cast<ImplicitCastExpr>(st)) {
                        if (cast->getCastKind() == CK_LValueToRValue) {
                                const Expr *sub = cast->getSubExpr()->IgnoreParens();

                                if (const auto *ref = dyn_cast<DeclRefExpr>(sub)) {
                                        if (const auto *v = dyn_cast<VarDecl>(ref->getDecl())) {
                                                read(v, ref->getExprLoc(), s);
                                        }
                                }
                        }

                        return;
                }

                if (const auto *rs = dyn_cast<ReturnStmt>(st)) {
                        if (last) {
                                for (const auto &[key, b] : borrows(rs->getRetValue(), s)) {
                                        if (rooted(key)) {
                                                effects.returns.insert(key);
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
                        const Effects *fx = effectsOf(call);

                        if (fx) {
                                for (const std::string &m : fx->moves) {
                                        bool whole = StringRef(m).ends_with(".*");
                                        Place p = substituted(
                                                whole ? m.substr(0, m.size() - 2) : m, call);

                                        if (!p.key.empty()) {
                                                move(p.key, whole, call->getExprLoc(), s);
                                        }
                                }
                        }

                        // f(&p): p is what f writes there, if it is known.
                        for (unsigned j = 0; j < call->getNumArgs(); j++) {
                                const auto *uo = dyn_cast<UnaryOperator>(
                                        call->getArg(j)->IgnoreParenCasts());

                                if (!uo || uo->getOpcode() != UO_AddrOf) {
                                        continue;
                                }

                                const auto *ref = dyn_cast<DeclRefExpr>(
                                        uo->getSubExpr()->IgnoreParens());
                                const auto *v = ref ? dyn_cast<VarDecl>(ref->getDecl())
                                                    : nullptr;

                                if (!v || !tracked(v)) {
                                        continue;
                                }

                                Borrows given;

                                if (fx) {
                                        if (auto at = fx->out.find(j); at != fx->out.end()) {
                                                for (const std::string &key : at->second) {
                                                        Place p = substituted(key, call);

                                                        if (!p.key.empty()) {
                                                                given[p.key] = {p.shown, {}};
                                                        }
                                                }
                                        }
                                }

                                s[v] = given;
                        }
                }
        }

        void assign(const BinaryOperator *bo, State &s)
        {
                const Expr *lhs = bo->getLHS()->IgnoreParens();

                if (const auto *ref = dyn_cast<DeclRefExpr>(lhs)) {
                        const auto *v = dyn_cast<VarDecl>(ref->getDecl());

                        if (v && tracked(v)) {
                                s[v] = borrows(bo->getRHS(), s);
                                return;
                        }
                }

                // *out = p: what a parameter points to is given p.
                if (const auto *uo = dyn_cast<UnaryOperator>(lhs);
                    uo && uo->getOpcode() == UO_Deref && last) {
                        const auto *ref =
                                dyn_cast<DeclRefExpr>(uo->getSubExpr()->IgnoreParenImpCasts());
                        const auto *p = ref ? dyn_cast<ParmVarDecl>(ref->getDecl()) : nullptr;

                        if (p && !assigned.count(p)) {
                                for (const auto &[key, b] : borrows(bo->getRHS(), s)) {
                                        if (rooted(key)) {
                                                effects.out[p->getFunctionScopeIndex()]
                                                        .insert(key);
                                        }
                                }
                        }
                }

                const auto *m = dyn_cast<MemberExpr>(lhs);
                const auto *f = m ? dyn_cast<FieldDecl>(m->getMemberDecl()) : nullptr;
                bool whole = holdsStorage(lhs->getType());

                if (whole || (f && holdsStorage(f))) {
                        Place p = objectPlace(lhs);

                        if (!p.key.empty()) {
                                move(p.key, whole, bo->getExprLoc(), s);
                        }
                }
        }
};

} // namespace

StaleCheck::StaleCheck(StringRef name, clang::tidy::ClangTidyContext *context)
        : ClangTidyCheck(name, context),
          projectRoot(normalizedPath(Options.get("ProjectRoot", ""))),
          vendor(Options.getLocalOrGlobal("VendorDirectory", "third_party").str()),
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

        // Other files' functions, as the last run wrote them: `M name key`
        // a storage it may move, `R name key` one its result may point into,
        // `O name index key` one what it writes through a parameter may.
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
                        Effects e = Flow(*this, *astContext, fn, known, learned, asked,
                                         nullptr)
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
                Flow(*this, *astContext, fn, known, learned, asked, &reported).run();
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

                        for (const std::string &key : e.returns) {
                                lines.push_back("R\t" + name + "\t" + key + "\n");
                        }

                        for (const auto &[index, keys] : e.out) {
                                for (const std::string &key : keys) {
                                        lines.push_back("O\t" + name + "\t" +
                                                        std::to_string(index) + "\t" +
                                                        key + "\n");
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

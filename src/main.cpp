#include "Lexer.h"
#include "Parser.h"
#include "ANTLRFileStream.h"
#include "CommonTokenStream.h"
#include "AST.h"
#include "Semantic.h"
#include "IR.h"
#include <iostream>
#include <memory>
#include <fstream>
#include <sstream>

int main(int argc, char** argv) {
    const bool emit_llvm = argc > 1 && std::string(argv[1]) == "--emit-llvm";
    if ((!emit_llvm && argc != 2) || (emit_llvm && (argc != 5 || std::string(argv[3]) != "-o"))) {
        std::cerr << "usage: rx <source-file> | rx --emit-llvm <source-file> -o <output.ll>\n";
        return 2;
    }
    const char* source = argv[emit_llvm ? 2 : 1];

    antlr4::ANTLRFileStream input;
    try {
        input.loadFromFile(source);
    } catch (const std::exception &e) {
        std::cerr << "cannot open " << source << ": " << e.what() << "\n";
        return 2;
    }

    rx::Lexer lexer(&input);
    antlr4::CommonTokenStream tokens(&lexer);
    rx::Parser parser(&tokens);

    rx::Parser::CrateContext* tree = parser.crate(); // build CST
    if(parser.getNumberOfSyntaxErrors() > 0) return 1;
    auto ASTtree = std::make_unique<CrateNode>(Crate,tree); // build AST
    SemanticCheck checker;
    SemanticResult result; // 记录semantic check结果，传给AST
    IRBuilder ir;
    // Semantic Check
    if(checker.hasSemanticError(ASTtree.get(),result)){
        return 1; // Reject
    }
    // Accept
    // IR
    try {
        ir.BuildIR(ASTtree.get(),result,emit_llvm); // 传入AST tree和semantic check给出的结果
        if(emit_llvm){
            std::ostringstream buffer;
            ir.PrintIR(buffer);
            std::ofstream output(argv[4]);
            if(!output) throw std::runtime_error("cannot create LLVM IR output");
            output << buffer.str();
            if(!output) throw std::runtime_error("cannot write LLVM IR output");
        }
    } catch(const std::exception& e){
        std::cerr << "codegen: " << e.what() << '\n';
        return 2;
    }
    return 0;
}

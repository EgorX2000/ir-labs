#pragma once
#include <cstdint>
#include <string>
#include <vector>
struct Document { std::string title,url; };
struct PostingSlot { bool used=false; std::string term; std::vector<uint32_t> docs; };
class SearchIndex { std::vector<Document> docs; PostingSlot* table=nullptr; uint32_t table_size=0;
 const PostingSlot* find(const std::string&) const;
 std::vector<uint32_t> parse(const std::string&,size_t&,int,std::string&)const; std::vector<uint32_t> all()const;
public: ~SearchIndex(); bool load(const std::string&,std::string&); std::vector<uint32_t> query(const std::string&,std::string&)const; const Document& document(uint32_t i)const{return docs[i];} };

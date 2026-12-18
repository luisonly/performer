#include "Model.h"

#include <new>

Model::Model(ClipBoardStorage &clipBoardStorage) :
    _clipBoard(*new (clipBoardStorage.data) ClipBoard(_project))
{}

Model::~Model() {
    _clipBoard.~ClipBoard();
}

void Model::init() {
    _project.clear();
    _clipBoard.clear();
}

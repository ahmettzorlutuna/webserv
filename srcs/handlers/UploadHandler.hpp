#ifndef UPLOADHANDLER_HPP
#define UPLOADHANDLER_HPP

#include "handlers/IRequestHandler.hpp"

// Answers POST by storing what the client sent in the `upload_store` directory of the
// location. A file that already exists is never overwritten: the new one gets a free name
// ("photo.png" -> "photo_1.png"). The answer is 201 with a Location header.
class UploadHandler : public IRequestHandler
{
public:
    UploadHandler();
    UploadHandler(const UploadHandler& other);
    UploadHandler& operator=(const UploadHandler& other);
    virtual ~UploadHandler();

    virtual HttpResponse handle(const HttpRequest& request, const RouteResult& route) const;

private:
    // The whole body is one file, an empty body an empty file. Its name is the part of the
    // request path after the path of the location ("/uploads/notes.txt" -> "notes.txt"); a
    // generated name is used when the path names no file or the name is not usable.
    HttpResponse saveRawBody(const HttpRequest& request, const RouteResult& route) const;

    // A multipart/form-data body (a browser form, `curl -F`): every part that has a file name
    // is a file, the form fields are ignored. The name the client sent is reduced to its last
    // part. If one file cannot be stored, the files of the same request are removed again and
    // the answer is 500; a form without any file, or a broken body, is a 400.
    HttpResponse saveForm(const HttpRequest& request, const RouteResult& route) const;
};

#endif

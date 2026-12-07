# The same greeting as hello.py, by another interpreter: in /cgi-bin a file that ends with .pl
# is run by perl. GET finds the name in the query string (hello.pl?name=Ali), POST in the body.
use strict;
use warnings;

sub escape {
    my ($text) = @_;
    $text =~ s/&/&amp;/g;
    $text =~ s/</&lt;/g;
    $text =~ s/>/&gt;/g;
    $text =~ s/"/&quot;/g;
    $text =~ s/'/&#x27;/g;
    return $text;
}

my $query = $ENV{QUERY_STRING} // '';
my $input = $query;
if (($ENV{REQUEST_METHOD} // '') eq 'POST') {
    local $/;                                   # no line separator: the whole body is read at once
    $input = <STDIN> // '';
}

my $name = 'world';
foreach my $field (split /&/, $input) {
    my ($key, $value) = split /=/, $field, 2;
    next unless defined $key && $key eq 'name' && defined $value && length $value;
    $value =~ tr/+/ /;
    $value =~ s/%([0-9A-Fa-f]{2})/chr(hex($1))/ge;
    $name = $value;
    last;
}

print "Content-Type: text/html; charset=utf-8\r\n\r\n";
printf <<'PAGE', escape($name), escape($query), $^V;
<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<title>hello.pl</title>
<link rel="stylesheet" href="/style.css">
</head>
<body>
<main>
<h1>Hello, %s!</h1>
<p>Query: <code>%s</code></p>
<p id="interpreter">Written by <code>perl</code> %vd.</p>
<p><a href="/cgi.html">Back to the CGI page</a></p>
</main>
</body>
</html>
PAGE

#include "driver/escaping/escape_sequences.h"

#include <gtest/gtest.h>

TEST(EscapeSequencesCase, ParseIdent1) {
    ASSERT_EQ(replaceEscapeSequences("SELECT SUM({fn CONVERT(abc, SQL_BIGINT)})"),
        "SELECT SUM(CAST(abc AS Int64))");
}

TEST(EscapeSequencesCase, ParseIdent2) {
    ASSERT_EQ(replaceEscapeSequences("SELECT SUM({fn CONVERT(`abc`, SQL_BIGINT)})"),
        "SELECT SUM(CAST(`abc` AS Int64))");
}

TEST(EscapeSequencesCase, ParseIdent3) {
    ASSERT_EQ(replaceEscapeSequences("SELECT SUM({fn CONVERT(`0 a b $ c`, SQL_BIGINT)})"),
        "SELECT SUM(CAST(`0 a b $ c` AS Int64))");
}

TEST(EscapeSequencesCase, ParseIdent4) {
    ASSERT_EQ(replaceEscapeSequences("SELECT SUM({fn CONVERT(abc.`0 a b $ c`, SQL_BIGINT)})"),
        "SELECT SUM(CAST(abc.`0 a b $ c` AS Int64))");
}

TEST(EscapeSequencesCase, ParseIdent5) {
    ASSERT_EQ(replaceEscapeSequences("SELECT SUM({fn CONVERT(`0 a b $ c`.abc, SQL_BIGINT)})"),
        "SELECT SUM(CAST(`0 a b $ c`.abc AS Int64))");
}

TEST(EscapeSequencesCase, ParseIdent6) {
    ASSERT_EQ(replaceEscapeSequences("SELECT SUM({fn CONVERT(abc.`0 a b $ c`.abc, SQL_BIGINT)})"),
        "SELECT SUM(CAST(abc.`0 a b $ c`.abc AS Int64))");
}

TEST(EscapeSequencesCase, ParseIdent7) {
    ASSERT_EQ(replaceEscapeSequences("SELECT SUM({fn CONVERT(`0 a b $ c`.abc.`0 a b $ c`, SQL_BIGINT)})"),
        "SELECT SUM(CAST(`0 a b $ c`.abc.`0 a b $ c` AS Int64))");
}

TEST(EscapeSequencesCase, ParseIdent_Negative1) {
    // Although this is not correct SQL, this is allowed for flexibility - `0 a b $ c` can be an
    // expression, for example a + b / c. This flexibility is to avoid strictness where it can, due
    // to developer's, mistake throw out a correct expression.
    ASSERT_EQ(replaceEscapeSequences("SELECT SUM({fn CONVERT(0 a b $ c, SQL_BIGINT)})"),
        "SELECT SUM(CAST(0 a b $ c AS Int64))");
}

TEST(EscapeSequencesCase, ParseIdent_Negative2) {
    // Similarly to Negative1
    ASSERT_EQ(replaceEscapeSequences("SELECT SUM({fn CONVERT(.abc, SQL_BIGINT)})"),
        "SELECT SUM(CAST(.abc AS Int64))");
}

TEST(EscapeSequencesCase, ParseIdent_Negative3) {
    // Similarly to Negative1
    ASSERT_EQ(replaceEscapeSequences("SELECT SUM({fn CONVERT(.`abc`, SQL_BIGINT)})"),
        "SELECT SUM(CAST(.`abc` AS Int64))");
}

TEST(EscapeSequencesCase, ParseIdent_Negative4) {
    ASSERT_EQ(replaceEscapeSequences("SELECT SUM({fn CONVERT(abc., SQL_BIGINT)})"),
        "SELECT SUM({fn CONVERT(abc., SQL_BIGINT)})");
}

TEST(EscapeSequencesCase, ParseIdent_Negative5) {
    ASSERT_EQ(replaceEscapeSequences("SELECT SUM({fn CONVERT(`abc`., SQL_BIGINT)})"),
        "SELECT SUM({fn CONVERT(`abc`., SQL_BIGINT)})");
}

TEST(EscapeSequencesCase, ParseIdent_Negative6) {
    ASSERT_EQ(replaceEscapeSequences("SELECT SUM({fn CONVERT(abc..abc, SQL_BIGINT)})"),
        "SELECT SUM({fn CONVERT(abc..abc, SQL_BIGINT)})");
}

TEST(EscapeSequencesCase, ParseConvert1) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn CONVERT(1, SQL_BIGINT)}"), "SELECT CAST(1 AS Int64)");
}

TEST(EscapeSequencesCase, ParseConvert2) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn CONVERT(-1.2, SQL_BIGINT)}"), "SELECT CAST(-1.2 AS Int64)");
}

TEST(EscapeSequencesCase, ParseConvert3) {
    ASSERT_EQ(replaceEscapeSequences("SELECT SUM({fn CONVERT(amount, SQL_BIGINT)})"), "SELECT SUM(CAST(amount AS Int64))");
}

TEST(EscapeSequencesCase, ParseConvert4) {
    ASSERT_EQ(replaceEscapeSequences("SELECT SUM({fn CONVERT(Custom_SQL_Query.amount, SQL_BIGINT)})"),
        "SELECT SUM(CAST(Custom_SQL_Query.amount AS Int64))");
}

TEST(EscapeSequencesCase, ParseConvert5) {
    ASSERT_EQ(replaceEscapeSequences("SELECT SUM({fn CONVERT(`Custom_SQL_Query`.`amount`, SQL_BIGINT)})"),
        "SELECT SUM(CAST(`Custom_SQL_Query`.`amount` AS Int64))");
}

TEST(EscapeSequencesCase, ParseConvert6_0) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn ROUND(1.1 + 2.4, 1)}"), "SELECT round(1.1 + 2.4, 1)");
}

TEST(EscapeSequencesCase, ParseConvert6) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn CONVERT({fn ROUND(1.1 + 2.4, 1)}, SQL_BIGINT)}"), "SELECT CAST(round(1.1 + 2.4, 1) AS Int64)");
}

TEST(EscapeSequencesCase, ParseConvertSqlDate) {
  ASSERT_EQ(replaceEscapeSequences("SELECT {fn CONVERT(col, SQL_DATE)}"),
            "SELECT CAST(col AS Date32)");
}

TEST(EscapeSequencesCase, ParseConvertSqlTypeDate) {
  ASSERT_EQ(replaceEscapeSequences("SELECT {fn CONVERT(col, SQL_TYPE_DATE)}"),
            "SELECT CAST(col AS Date32)");
}

TEST(EscapeSequencesCase, ParseConcat) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn CONCAT('a', 'b')}"), "SELECT concat('a', 'b')");

    ASSERT_EQ(replaceEscapeSequences("SELECT {fn CONCAT(`table`.`field1`, `table`.`field1`)}"),
        "SELECT concat(`table`.`field1`, `table`.`field1`)");

    ASSERT_EQ(replaceEscapeSequences("SELECT {fn CONCAT({fn CONCAT(`table`.`field1`, '.')}, `table`.`field1`)}"),
        "SELECT concat(concat(`table`.`field1`, '.'), `table`.`field1`)");
}

TEST(EscapeSequencesCase, ParseRound) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn ROUND(1.1 + 2.4, 1)}"), "SELECT round(1.1 + 2.4, 1)");
}

TEST(EscapeSequencesCase, ParseFloor) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn FLOOR(1.1 + 2.4, 1)}"), "SELECT floor(1.1 + 2.4, 1)");
}

TEST(EscapeSequencesCase, ParsePower) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn POWER(`f_g38d`.`hsf_thkd_wect_fxge`,2)}"), "SELECT pow(`f_g38d`.`hsf_thkd_wect_fxge`,2)");
}

TEST(EscapeSequencesCase, ParseSqrt) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn SQRT(1 + 1)}"), "SELECT sqrt(1 + 1)");
}

TEST(EscapeSequencesCase, ParseAbs) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn ABS(1 + 1)}"), "SELECT abs(1 + 1)");
}

TEST(EscapeSequencesCase, ParseAbsMinus) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn ABS(-1 + -1)}"), "SELECT abs(-1 + -1)");
}
TEST(EscapeSequencesCase, ParseOperatorWithoutSpaces) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn ABS(1+2)}"), "SELECT abs(1+2)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn ROUND(10, 2*1)}"), "SELECT round(10, 2*1)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn LENGTH('a'||'b')}"), "SELECT lengthUTF8('a'||'b')");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn CONVERT(1+2, SQL_BIGINT)}"), "SELECT CAST(1+2 AS Int64)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {d '2020-01-01'}, {fn ABS(1+2)}"), "SELECT toDate32('2020-01-01'), abs(1+2)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn ABS({odbc_positional_1:Nullable(Int32)}+1)}"),
        "SELECT abs({odbc_positional_1:Nullable(Int32)}+1)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn ABS(1+{odbc_positional_1:Nullable(Int32)})}"),
        "SELECT abs(1+{odbc_positional_1:Nullable(Int32)})");
}

TEST(EscapeSequencesCase, ParseHeredoc) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn LENGTH($$abc$$)}"), "SELECT lengthUTF8($$abc$$)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn LENGTH($tag$a), b$tag$)}"), "SELECT lengthUTF8($tag$a), b$tag$)");
}

TEST(EscapeSequencesCase, ParseDoubleQuotedName) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn LENGTH(\"a)b,c\")}"), "SELECT lengthUTF8(\"a)b,c\")");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn ABS(1+\"x\")}"), "SELECT abs(1+\"x\")");
}

TEST(EscapeSequencesCase, ParseOperatorBeforeLiteral) {
    // An operator ends where a literal starts, so a comma in the literal isn't an argument separator.
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn LOCATE('a',+\"x,y\")}"),
        "SELECT position(+\"x,y\",'a',accurateCast(1,'UInt64'))");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn LOCATE('a',+$$x,y$$)}"),
        "SELECT position(+$$x,y$$,'a',accurateCast(1,'UInt64'))");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn LOCATE('a',+'x,y')}"),
        "SELECT position(+'x,y','a',accurateCast(1,'UInt64'))");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn CONVERT(1+$$a,b$$, SQL_BIGINT)}"), "SELECT CAST(1+$$a,b$$ AS Int64)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn CONVERT(1+\"a,b\", SQL_BIGINT)}"), "SELECT CAST(1+\"a,b\" AS Int64)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn CONVERT(1+'a,b', SQL_BIGINT)}"), "SELECT CAST(1+'a,b' AS Int64)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn CONVERT(1+`a,b`, SQL_BIGINT)}"), "SELECT CAST(1+`a,b` AS Int64)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn LENGTH(+`a)b`)}"), "SELECT lengthUTF8(+`a)b`)");
}

TEST(EscapeSequencesCase, BracesInLiterals) {
    // A literal or a comment is data: an escape in it isn't translated.
    for (const char * query : {
             "SELECT '{fn ABS(4+5)}'",
             "SELECT '{fn ABS(4 + 5)}'",
             "SELECT \"{fn ABS(4+5)}\"",
             "SELECT `{fn ABS(4+5)}`",
             "SELECT $${fn ABS(4+5)}$$",
             "SELECT \xE2\x80\x98{fn ABS(4+5)}\xE2\x80\x99",
             "SELECT 1 /* {fn ABS(4+5)} */",
             "SELECT 1 -- {fn ABS(4+5)}",
         }) {
        ASSERT_EQ(replaceEscapeSequences(query), query);
    }

    // The examples of #705: the literal is kept, and the escape sequences outside it are translated.
    ASSERT_EQ(replaceEscapeSequences("SELECT '{fn UCASE(x)}' AS s"), "SELECT '{fn UCASE(x)}' AS s");
    ASSERT_EQ(replaceEscapeSequences("SELECT '{fn SPACE(2)}', {fn ABS(1)}"), "SELECT '{fn SPACE(2)}', abs(1)");
    ASSERT_EQ(replaceEscapeSequences("SELECT '{x}', {fn ABS(1)}"), "SELECT '{x}', abs(1)");
    ASSERT_EQ(replaceEscapeSequences("SELECT format('{}-{}', 'a', 'b'), {fn ABS(1)}"), "SELECT format('{}-{}', 'a', 'b'), abs(1)");

    // A brace in a literal doesn't end the escape around it.
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn LENGTH($$)}{fn ABS(1)$$)}"), "SELECT lengthUTF8($$)}{fn ABS(1)$$)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn LENGTH($$a}{b$$)}"), "SELECT lengthUTF8($$a}{b$$)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn LENGTH(1+\"}{\")}"), "SELECT lengthUTF8(1+\"}{\")");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn LENGTH('a}b')}"), "SELECT lengthUTF8('a}b')");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn LENGTH(`a}b`)}"), "SELECT lengthUTF8(`a}b`)");
    ASSERT_EQ(replaceEscapeSequences("SELECT \"}\", {fn ABS(1+2)}"), "SELECT \"}\", abs(1+2)");
    ASSERT_EQ(replaceEscapeSequences("SELECT /* } */ {fn ABS(1+2)}"), "SELECT /* } */ abs(1+2)");

    // A literal after the function, inside the braces, isn't a valid escape: the query is sent as it is.
    for (const char * query : {
             "SELECT {fn ABS(1)\"}\" {fn ABS(2)}",
             "SELECT {fn ABS(1)\"}\", {d '2020-01-01'}",
             "SELECT {fn ABS(1)$$}$$, {fn ABS(2)}",
             "SELECT {fn ABS(1)+$$}$$, {fn ABS(2)}",
         }) {
        ASSERT_EQ(replaceEscapeSequences(query), query);
    }
}

TEST(EscapeSequencesCase, ParseArrayArgument) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn CONVERT([7,9][2] , SQL_BIGINT)}"), "SELECT CAST([7,9][2]  AS Int64)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn CONVERT([[1,2],[3]][1][2], SQL_BIGINT)}"),
        "SELECT CAST([[1,2],[3]][1][2] AS Int64)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn CONVERT([1, 'a,]', 3][1] , SQL_BIGINT)}"),
        "SELECT CAST([1, 'a,]', 3][1]  AS Int64)");
}

TEST(EscapeSequencesCase, ParseComment) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn CONVERT(8 /*a,b*/ , SQL_BIGINT)}"), "SELECT CAST(8 /*a,b*/  AS Int64)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn CONVERT(8 /* /* a,b */ ) */ , SQL_BIGINT)}"),
        "SELECT CAST(8 /* /* a,b */ ) */  AS Int64)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn CONVERT(8 -- a,b)\n, SQL_BIGINT)}"), "SELECT CAST(8 -- a,b)\n AS Int64)");
}

TEST(EscapeSequencesCase, ParseDollarInName) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn LOCATE(foo$tag$ , bar$tag$ )}"),
        "SELECT position( bar$tag$ ,foo$tag$ ,accurateCast(1,'UInt64'))");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn CONVERT(1+foo$tag$, SQL_BIGINT)}"), "SELECT CAST(1+foo$tag$ AS Int64)");
}

TEST(EscapeSequencesCase, ParseEscapedBacktick) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn ABS(1+`x\\`y` )}"), "SELECT abs(1+`x\\`y` )");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn ABS(`x\\`,y`)}"), "SELECT abs(`x\\`,y`)");
}

TEST(EscapeSequencesCase, ParseUnicodeQuotes) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn CONVERT(\xE2\x80\x98" "1,2\xE2\x80\x99 , SQL_VARCHAR)}"),
        "SELECT CAST(\xE2\x80\x98" "1,2\xE2\x80\x99  AS String)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn CONVERT(1+\xE2\x80\x9C" "a,b\xE2\x80\x9D, SQL_BIGINT)}"),
        "SELECT CAST(1+\xE2\x80\x9C" "a,b\xE2\x80\x9D AS Int64)");
}

TEST(EscapeSequencesCase, ParseAbsm1) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn ABS(-1)}"), "SELECT abs(-1)");
}

TEST(EscapeSequencesCase, ParseAbs2) {
    ASSERT_EQ(
        replaceEscapeSequences("SELECT COUNT({fn ABS(`test.odbc1`.`err_orr_arr`)})"), "SELECT COUNT(abs(`test.odbc1`.`err_orr_arr`))");
}
TEST(EscapeSequencesCase, ParseAbs3) {
    ASSERT_EQ(replaceEscapeSequences("SELECT COUNT({fn ABS(`err_orr_arr`)})"), "SELECT COUNT(abs(`err_orr_arr`))");
}
TEST(EscapeSequencesCase, ParseAbs4) {
    ASSERT_EQ(replaceEscapeSequences(
                  "SELECT COUNT({fn ABS(`test.odbc1`.`err_orr_arr`)}) AS `TEMP_Calculation_559572257702191122__2716881070__0_`"),
        "SELECT COUNT(abs(`test.odbc1`.`err_orr_arr`)) AS `TEMP_Calculation_559572257702191122__2716881070__0_`");
}

TEST(EscapeSequencesCase, ParseTruncate) {
    ASSERT_EQ(replaceEscapeSequences("SELECT CAST({fn TRUNCATE(1.1 + 2.4, 1)} AS INTEGER) AS `yr_date_ok`"),
        "SELECT CAST(trunc(1.1 + 2.4, 1) AS INTEGER) AS `yr_date_ok`");
    //ASSERT_EQ(
    //    replaceEscapeSequences("SELECT CAST({fn TRUNCATE(EXTRACT(YEAR FROM `Custom_SQL_Query`.`date`),0)} AS INTEGER) AS `yr_date_ok`"),
    //          "TODO: convert extract() function"
    //);
}

TEST(EscapeSequencesCase, ParseCurdate1) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn CURDATE()}"), "SELECT today()");
}


TEST(EscapeSequencesCase, ParseTimestampdiff2) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn TIMESTAMPDIFF(SQL_TSI_DAY,CAST(`test`.`odbc1`.`datetime` AS DATE),{fn CURDATE()} )}"),
        "SELECT dateDiff('day',CAST(`test`.`odbc1`.`datetime` AS DATE),today() )");
}

TEST(EscapeSequencesCase, Parsetimestampdiff) {
    ASSERT_EQ(replaceEscapeSequences(
                  "SELECT {fn TIMESTAMPDIFF(SQL_TSI_DAY,CAST(`activity`.`min_activation_yabrowser` AS DATE),CAST(`activity`.`date` AS "
                  "DATE))} AS `Calculation_503558746242125826`, SUM({fn CONVERT(1, SQL_BIGINT)}) AS `sum_Number_of_Records_ok`"),
        "SELECT dateDiff('day',CAST(`activity`.`min_activation_yabrowser` AS DATE),CAST(`activity`.`date` AS DATE)) AS "
        "`Calculation_503558746242125826`, SUM(CAST(1 AS Int64)) AS `sum_Number_of_Records_ok`");
}

TEST(EscapeSequencesCase, ParseTimestampadd1) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn TIMESTAMPADD(SQL_TSI_YEAR, 1, {fn CURDATE()})}"), "SELECT addYears( today(),  1)");
}

TEST(EscapeSequencesCase, ParseTimestampadd2) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn  TIMESTAMPADD(  SQL_TSI_YEAR  ,  1  ,  {fn  CURDATE()  }  )  }"),
        "SELECT addYears(  today()    ,   1  )");
}

TEST(EscapeSequencesCase, ParseTimestampadd3) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn TIMESTAMPADD(SQL_TSI_DAY,1,CAST({fn CURRENT_TIMESTAMP(0)} AS DATE))}"),
        "SELECT addDays(CAST(now64(0) AS DATE), 1)");
}

TEST(EscapeSequencesCase, ParseTimestampadd4) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn TIMESTAMPADD( SQL_TSI_DAY , 1 , CAST( {fn CURRENT_TIMESTAMP( 0 ) }  AS  DATE ) ) } "),
        "SELECT addDays( CAST( now64( 0 )  AS  DATE ) ,  1 ) ");
}

TEST(EscapeSequencesCase, ParseTimestampadd5) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn TIMESTAMPADD(SQL_TSI_DAY, CAST(CAST(1 AS DATE) AS DATE), 1)}"),
        "SELECT addDays( 1,  CAST(CAST(1 AS DATE) AS DATE))");
}

TEST(EscapeSequencesCase, ParseTimestampadd6) {
    ASSERT_EQ(
        replaceEscapeSequences(
            "SELECT {fn TIMESTAMPADD(SQL_TSI_DAY,(({fn MOD(({fn DAYOFWEEK(CAST(`publishers_report`.`install_date` AS DATE))}), 7)})),1)}"),
        "SELECT addDays(1, ((modulo((if(toDayOfWeek(CAST(`publishers_report`.`install_date` AS DATE)) = 7, 1, "
        "toDayOfWeek(CAST(`publishers_report`.`install_date` AS DATE)) + 1)), 7))))");
}

TEST(EscapeSequencesCase, ParseTimestampadd7) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn TIMESTAMPADD(SQL_TSI_HOUR,EXTRACT(HOUR FROM `abc`.`xyz`),CAST(`klm`.`nop` AS DATE))}"),
        "SELECT addHours(CAST(`klm`.`nop` AS DATE), EXTRACT(HOUR FROM `abc`.`xyz`))");
}

TEST(EscapeSequencesCase, ParseCurrentTimestamp1) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn CURRENT_TIMESTAMP}"), "SELECT now64()");
}
TEST(EscapeSequencesCase, ParseCurrentTimestamp2) {
    ASSERT_EQ(replaceEscapeSequences("SELECT  {fn  CURRENT_TIMESTAMP } "), "SELECT  now64() ");
}

TEST(EscapeSequencesCase, ParseExtract1) {
    ASSERT_EQ(replaceEscapeSequences(
                  "SELECT CAST({fn TRUNCATE(EXTRACT(YEAR FROM `odbc1`.`date`),0)} AS INTEGER) AS `yr_date_ok` FROM `test`.`odbc1`"),
        "SELECT CAST(trunc(EXTRACT(YEAR FROM `odbc1`.`date`),0) AS INTEGER) AS `yr_date_ok` FROM `test`.`odbc1`");
}

TEST(EscapeSequencesCase, ParseExtract2) {
    ASSERT_EQ(
        replaceEscapeSequences("SELECT CAST({fn TRUNCATE(EXTRACT(YEAR FROM `Custom_SQL_Query`.`date`),0)} AS INTEGER) AS `yr_date_ok`"),
        "SELECT CAST(trunc(EXTRACT(YEAR FROM `Custom_SQL_Query`.`date`),0) AS INTEGER) AS `yr_date_ok`"
        //"SELECT CAST(trunc(toYear(`Custom_SQL_Query`.`date`), 0) AS INTEGER) AS `yr_date_ok`"
    );
}

TEST(EscapeSequencesCase, ParseQuarter) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn QUARTER(`Custom_SQL_Query`.`date`)} AS `qr_sentDate_ok`"),
        "SELECT toQuarter(`Custom_SQL_Query`.`date`) AS `qr_sentDate_ok`");
}

TEST(EscapeSequencesCase, ParseDayOfWeek1) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn DAYOFWEEK(`Custom_SQL_Query`.`date`)} AS `dw_sentDate_ok`"),
        "SELECT if(toDayOfWeek(`Custom_SQL_Query`.`date`) = 7, 1, toDayOfWeek(`Custom_SQL_Query`.`date`) + 1) AS `dw_sentDate_ok`");
}

TEST(EscapeSequencesCase, ParseDayOfWeek2) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn DAYOFWEEK(CAST('2018-04-15' AS DATE))}, 1, 'sun'"),
        "SELECT if(toDayOfWeek(CAST('2018-04-15' AS DATE)) = 7, 1, toDayOfWeek(CAST('2018-04-15' AS DATE)) + 1), 1, 'sun'");
}


TEST(EscapeSequencesCase, ParseCurrentTimestamp) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn CURRENT_TIMESTAMP(0)} AS `timeStamp`"), "SELECT now64(0) AS `timeStamp`");
}


/* TODO?:
TEST(EscapeSequencesCase, ParseComplexDateExpr) {
    ASSERT_EQ(
        replaceEscapeSequences(
            "SELECT CAST({fn TRUNCATE(EXTRACT(YEAR FROM {fn TIMESTAMPADD(SQL_TSI_DAY,(-1 * ({fn DAYOFWEEK(`EmailDataD`.`sentDate`)} - 1)),CAST(`EmailDataD`.`sentDate` AS DATE))}),0)} AS INTEGER) AS `yr_Calculation_ok`"),
        "SELECT CAST(trunc(toYear(addDays(CAST(`EmailDataD`.`sentDate` AS DATE), (-1 *(toDayOfWeek(`EmailDataD`.`sentDate`) - 1)))), 0) AS INTEGER) AS `yr_Calculation_ok`"
    );
}

TEST(EscapeSequencesCase, ParseComplexDateExpr2) {
    ASSERT_EQ(
        replaceEscapeSequences(
            "WHERE (({fn TIMESTAMPADD(SQL_TSI_DAY,(-1 * ({fn DAYOFWEEK(`EmailDataD`.`sentDate`)} - 1)),CAST(`EmailDataD`.`sentDate` AS DATE))} >= {ts '2017-01-01 00:00:00'}) AND ({fn TIMESTAMPADD(SQL_TSI_DAY,(-1 *({fn DAYOFWEEK(`EmailDataD`.`sentDate`)} - 1)),CAST(`EmailDataD`.`sentDate` AS DATE))} < {ts '2018-01-01 00:00:00'}))"),
        "WHERE ((addDays(CAST(`EmailDataD`.`sentDate` AS DATE), (-1 *(toDayOfWeek(`EmailDataD`.`sentDate`) - 1))) >= toDateTime('2017-01-01 00:00:00')) AND (addDays(CAST(`EmailDataD`.`sentDate` AS DATE), (-1 *(toDayOfWeek(`EmailDataD`.`sentDate`) - 1))) < toDateTime('2018-01-01 00:00:00')))"
    );
}
*/

TEST(EscapeSequencesCase, ParameterizedFunctionCalls) {
    // A directly mapped function
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn LENGTH(?)}"), "SELECT lengthUTF8(?)");

    // A custom mapped function
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn CONVERT(?, SQL_BIGINT)}"), "SELECT CAST(? AS Int64)");
}

TEST(EscapeSequencesCase, DateTime) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {t '15:04:05'}"), "SELECT cast('15:04:05' as Time)");

    ASSERT_EQ(replaceEscapeSequences("SELECT {d '2017-01-01'}"), "SELECT toDate32('2017-01-01')");

    ASSERT_EQ(replaceEscapeSequences("SELECT {ts '2017-01-01 10:01:01'}"), "SELECT toDateTime64('2017-01-01 10:01:01', 9)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {ts '2017-01-01 10:01:01.555'}"), "SELECT toDateTime64('2017-01-01 10:01:01.555', 9)");

    // Strange date format. Symbols after last dot shouldn't be cutted off.
    ASSERT_EQ(replaceEscapeSequences("SELECT {ts '2017.01.01 10:01:01'}"), "SELECT toDateTime64('2017.01.01 10:01:01', 9)");
}

TEST(EscapeSequencesCase, ClickHouseParametersInEscapeSequences) {
    ASSERT_EQ(replaceEscapeSequences("{fn BIT_LENGTH({odbc_positional_1:Nullable(String)})}"), "(length({odbc_positional_1:Nullable(String)}) * 8)");
}

TEST(EscapeSequencesCase, LCASE) {
    ASSERT_EQ(replaceEscapeSequences("{fn LCASE(`dm_ExperimentsData`.`Campaign`)}"), "lowerUTF8(`dm_ExperimentsData`.`Campaign`)");
}

TEST(EscapeSequencesCase, LTRIM) {
    ASSERT_EQ(replaceEscapeSequences("{fn LTRIM(`dm_ExperimentsData`.`Campaign`)}"),
        "replaceRegexpOne(`dm_ExperimentsData`.`Campaign`, '^\\\\s+', '')");
}

TEST(EscapeSequencesCase, BIT_LENGTH) {
    ASSERT_EQ(replaceEscapeSequences("{fn BIT_LENGTH('Hello World!')}"), "(length('Hello World!') * 8)");
}

TEST(EscapeSequencesCase, OperatorsWithoutSpaces) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn ABS(1+2)}"), "SELECT abs(1+2)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn ABS(-1-2)}"), "SELECT abs(-1-2)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn ROUND(10, 2*1)}"), "SELECT round(10, 2*1)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn LENGTH('a'||'b')}"), "SELECT lengthUTF8('a'||'b')");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn CONVERT(1+2, SQL_BIGINT)}"), "SELECT CAST(1+2 AS Int64)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn SPACE(1+1)}"), "SELECT repeat(' ', 1+1)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn TIMESTAMPADD(SQL_TSI_DAY, 1+1, {d '2020-01-01'})}"),
        "SELECT addDays( toDate32('2020-01-01'),  1+1)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {d '2020-01-01'}, {fn ABS(1+2)}"), "SELECT toDate32('2020-01-01'), abs(1+2)");
}

TEST(EscapeSequencesCase, ArraysInArguments) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn CONVERT([1,2][2], SQL_INTEGER)}"), "SELECT CAST([1,2][2] AS Int32)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn CONVERT([1, 2][2], SQL_INTEGER)}"), "SELECT CAST([1, 2][2] AS Int32)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn CONVERT([[1, 2], [3]][1][2], SQL_INTEGER)}"),
        "SELECT CAST([[1, 2], [3]][1][2] AS Int32)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn LOCATE('b', ['a', 'b'][2])}"),
        "SELECT position( ['a', 'b'][2],'b',accurateCast(1,'UInt64'))");
}

TEST(EscapeSequencesCase, SpacesInEscapeSequences) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn ABS(1\v)}"), "SELECT abs(1\v)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn\tABS(1\r\n)}"), "SELECT abs(1\r\n)");
}

TEST(EscapeSequencesCase, QuotedTextInArguments) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn LENGTH($$a)b$$)}"), "SELECT lengthUTF8($$a)b$$)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn CONVERT($tag$a,b$tag$, SQL_VARCHAR)}"), "SELECT CAST($tag$a,b$tag$ AS String)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn LOCATE('b', $$a,b$$)}"), "SELECT position( $$a,b$$,'b',accurateCast(1,'UInt64'))");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn ABS(\"a)b\")}"), "SELECT abs(\"a)b\")");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn CONVERT(\"a,b\", SQL_BIGINT)}"), "SELECT CAST(\"a,b\" AS Int64)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn CONVERT(\"t\".\"a,b\", SQL_BIGINT)}"), "SELECT CAST(\"t\".\"a,b\" AS Int64)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn ABS(`café`)}"), "SELECT abs(`café`)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {d 'a''b'}"), "SELECT toDate32('a''b')");
}

TEST(EscapeSequencesCase, CommentsInEscapeSequences) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn ABS(1 /* ) */)}"), "SELECT abs(1 /* ) */)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn CONVERT(1 /* , */, SQL_BIGINT)}"), "SELECT CAST(1 /* , */ AS Int64)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn CONVERT(1 -- ,\n, SQL_BIGINT)}"), "SELECT CAST(1 -- ,\n AS Int64)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn CONVERT(1, /* type */ SQL_BIGINT)}"), "SELECT CAST(1 AS Int64)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn /* function */ ABS(1)}"), "SELECT abs(1)");
}

TEST(EscapeSequencesCase, UnclosedQuotedTextInArguments) {
    // The escape sequence fails, so the query is sent unchanged, also its other escape sequences.
    for (const std::string query : {
        "SELECT {fn ABS(1)}, {fn LENGTH('a)}",
        "SELECT {fn ABS(1)}, {fn LENGTH(\"a)}",
        "SELECT {fn ABS(1)}, {fn LENGTH(`a)}",
        "SELECT {fn ABS(1)}, {fn LENGTH($$a)}",
        "SELECT {fn ABS(1)}, {fn CONVERT($$a, SQL_VARCHAR)}",
        "SELECT {fn ABS(1)}, {fn ABS(1 /* )}",
        "SELECT {fn ABS(1)}, {p:$$}",
        "SELECT {fn ABS(1)}, {p:Enum8($$a)}",
        // A $tag$ that the escape sequence does not close: the server reads a heredoc when the query, also
        // after the translation, has the closing tag
        "SELECT {fn ABS($t$x)}, $t$",
        "SELECT {fn ABS({fn LENGTH($t$x)})}, $t$",
        "SELECT {fn DIFFERENCE($t$, 'Rupert')}",
        "SELECT {fn LENGTH($col$value)}",
        "SELECT {fn ABS(a.$t$x)}",
        "SELECT {fn ABS($t$x:1)}, $t$",
        "SELECT {fn ABS(a.:1)}",
    }) {
        ASSERT_EQ(replaceEscapeSequences(query), query);
    }

    // The escape sequence closes the heredoc, so the '}' in it is a part of the heredoc
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn LENGTH($t$x)}{fn ABS(1)$t$)}"), "SELECT lengthUTF8($t$x)}{fn ABS(1)$t$)");
}

TEST(EscapeSequencesCase, BraceInQuotedTextOrComment) {
    // A brace in a string literal, a comment, a quoted name or a heredoc doesn't count in the braces of the
    // escape sequence, so the escape sequence ends at its own '}'
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn ABS(x /* { */)} AS a, 2 AS b -- }"), "SELECT abs(x /* { */) AS a, 2 AS b -- }");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn CONCAT(x, \"{\")} AS a -- }\n, 2 AS b"), "SELECT concat(x, \"{\") AS a -- }\n, 2 AS b");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn LENGTH($${$$)} AS a, 2 AS b -- }"), "SELECT lengthUTF8($${$$) AS a, 2 AS b -- }");
    ASSERT_EQ(replaceEscapeSequences("SELECT {d '2020-01-01' /* { */} AS a, 2 AS b -- }"), "SELECT toDate32('2020-01-01') AS a, 2 AS b -- }");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn CONCAT(x, '{')}, {fn CONCAT(y, '}')}"), "SELECT concat(x, '{'), concat(y, '}')");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn LCASE(`{`)} AS a, 2 AS b -- }"), "SELECT lowerUTF8(`{`) AS a, 2 AS b -- }");

    // Only spaces and comments follow the escape sequence in its text, so the escape is translated, and they are
    // kept: a line comment also hides the text after the '}' that ends the text
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn ABS(x /* { */)} -- }\nFROM t"), "SELECT abs(x /* { */) -- }\nFROM t");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn ABS(-2 /* { */)} -- } + 3"), "SELECT abs(-2 /* { */) -- } + 3");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn ABS(-2 /* { */)}  -- }\n+ 3"), "SELECT abs(-2 /* { */)  -- }\n+ 3");

    // A '}' in a comment after the escape sequence is a part of the comment
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn ABS(-2 /* { */)} /* } */ + 3"), "SELECT abs(-2 /* { */) /* } */ + 3");

    // An escape sequence that the parser does not know is copied as it is, once. When it is in another escape
    // sequence, the outer escape sequence is copied as it is too.
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn FOO /* { */} -- }\n, 1"), "SELECT {fn FOO /* { */} -- }\n, 1");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn INSERT /* { */} -- }\n, 1"), "SELECT {fn INSERT /* { */} -- }\n, 1");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn ABS({fn FOO /* { */})} -- }\n, 1"),
        "SELECT {fn ABS({fn FOO /* { */})} -- }\n, 1");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn ABS({fn FOO})}"), "SELECT {fn ABS({fn FOO})}");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn ABS({fn FOO /* x */})}, {fn ABS(1)}"), "SELECT {fn ABS({fn FOO /* x */})}, abs(1)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn ABS(1)}, {fn FOO /* { */} -- }\n, 1"),
        "SELECT abs(1), {fn FOO /* { */} -- }\n, 1");
}

TEST(EscapeSequencesCase, JsonTextAndEmptyBraces) {
    // JSON text, for example in a string literal, looks like a `{name:type}` query parameter, and can have `{}`.
    // Both are copied as they are.
    for (const std::string query : {
        "INSERT INTO t FORMAT JSONEachRow {\"n\": 1, \"s\": \"hello\"} {}",
        "INSERT INTO t VALUES ('{\"e\" : \"a\"}'), ('{}')",
        "SELECT length(JSONMergePatch('{}', concat(repeat('{\"a\":', 100000), '1', repeat('}', 100000))))",
        "SELECT { /* c */ }, {}",
    }) {
        ASSERT_EQ(replaceEscapeSequences(query), query);
    }

    ASSERT_EQ(replaceEscapeSequences("SELECT {fn ABS(1)}, '{}', {}"), "SELECT abs(1), '{}', {}");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn ABS(1)}, '{ \"e\" : \"a\" }'"), "SELECT abs(1), '{ \"e\" : \"a\" }'");
    ASSERT_EQ(replaceEscapeSequences("SELECT { p : String }, {fn ABS(1)}"), "SELECT { p : String }, abs(1)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn ABS({ p : Int32 })}"), "SELECT abs({ p : Int32 })");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn CONCAT(x, {})}"), "SELECT concat(x, {})");
    ASSERT_EQ(replaceEscapeSequences("SELECT { /* { */ } -- }\n, {fn ABS(1)}"), "SELECT { /* { */ } -- }\n, abs(1)");

    // A query parameter is the whole text in its braces
    ASSERT_EQ(replaceEscapeSequences("SELECT {d '2020-01-01' x : y}"), "SELECT {d '2020-01-01' x : y}");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn ABS(1)}, {d '2020-01-01' x : y}"), "SELECT {fn ABS(1)}, {d '2020-01-01' x : y}");
}

TEST(EscapeSequencesCase, SpacesAndAsteriskAfterDotInArguments) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn ABS(\"t\". x )}"), "SELECT abs(\"t\". x )");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn ABS(t./* , */x)}"), "SELECT abs(t./* , */x)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn CONCAT(\"t\".* )}"), "SELECT concat(\"t\".* )");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn CONCAT(t.*, 'a')}"), "SELECT concat(t.*, 'a')");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn ABS(t. )}"), "SELECT {fn ABS(t. )}");
}

TEST(EscapeSequencesCase, TupleIndexesInArguments) {
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn ABS(t.1)}"), "SELECT abs(t.1)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn ABS(\"t\".1 )}"), "SELECT abs(\"t\".1 )");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn ABS(`t`.1.2)}"), "SELECT abs(`t`.1.2)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn CONVERT(t.a.1, SQL_BIGINT)}"), "SELECT CAST(t.a.1 AS Int64)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn CONVERT(t.1.a, SQL_BIGINT)}"), "SELECT CAST(t.1.a AS Int64)");
    ASSERT_EQ(replaceEscapeSequences("SELECT {fn ABS(t.1.)}"), "SELECT {fn ABS(t.1.)}");
}
